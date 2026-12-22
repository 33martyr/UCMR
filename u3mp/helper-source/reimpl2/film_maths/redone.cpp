// film-maths: vector, quaternion and bound-frame maths of the film player, and the film's render settings.
// Clean-room implementation from spec/film_maths.md (behaviour specification only).
//
// Floats are handled as 32-bit patterns through the shared f_* tools (CONVENTIONS.h, already in scope in
// u3x_fixes.cpp). Sine, arc tangent and power use a few x87 instructions (fsin, fpatan, fyl2x/f2xm1/fscale), which the
// f_* tools lack; each asm block takes and returns bit patterns through memory and leaves the x87 stack empty.

extern "C" {
void u3x_frame_parent(uintptr_t base, uint8_t *frame);
uint8_t *u3x_rp_rs(uintptr_t base);
void u3x_ovr_blend(uintptr_t base, uint32_t t, uint8_t *addr, const void *val, int32_t frames, uint8_t *owner);
void u3x_ovr_release(uintptr_t base, uint8_t *addr, uint8_t *owner);
}

namespace film_maths {

constexpr uint32_t ZERO = 0u;
constexpr uint32_t SIGN = 0x80000000u;
constexpr uint32_t QNAN = 0x7fc00000u;
constexpr uint32_t HALF = 0x3f000000u;          // 0.5
constexpr uint32_t TWO = 0x40000000u;           // 2.0
constexpr uint32_t NINE = 0x41100000u;          // 9.0
constexpr uint32_t TWENTY = 0x41a00000u;        // 20.0
constexpr uint32_t FORTY = 0x42200000u;         // 40.0
constexpr uint32_t TINY_SQ = 0x0da24260u;       // 1e-30: shortest squared length that still counts as a direction
constexpr uint32_t LINEAR_FROM = 0x3f7fbe77u;   // 0.999: from this cosine on the blend is linear
constexpr uint32_t NEG_TINY_DOT = 0xb3d6bf95u;  // -1e-7: a blend dot product must be below this to flip q1
constexpr uint32_t GAMMA_EXP = 0x400ccccdu;     // 2.2
constexpr uint32_t K_POINT2 = 0x3e4ccccdu;      // 0.2
constexpr uint32_t K_POINT4 = 0x3ecccccdu;      // 0.4
constexpr uint32_t K_POINT6 = 0x3f19999au;      // 0.6
constexpr uint32_t NEAR_MIN = 0x3d4ccccdu;      // 0.05

constexpr uintptr_t FILM_WRITER = 0x17c3ba8u;   // image offset of the film writer W
constexpr uintptr_t DEBUG_OFF = 0x17d7ad8u;     // image offset of the debug switch byte
constexpr int32_t HOLD_SHORT = 200;
constexpr int32_t HOLD_LONG = 100151;

struct V4 {
    uint32_t x, y, z, w;
};

// ---- loads, stores and scalar rules

[[gnu::always_inline]] inline uint32_t lane(const void *p, uintptr_t i) {
    uint32_t v;
    __builtin_memcpy(&v, static_cast<const uint8_t *>(p) + 4 * i, 4);
    return v;
}
[[gnu::always_inline]] inline void put(void *p, uintptr_t i, uint32_t v) {
    __builtin_memcpy(static_cast<uint8_t *>(p) + 4 * i, &v, 4);
}
[[gnu::always_inline]] inline V4 load(const void *p) { return {lane(p, 0), lane(p, 1), lane(p, 2), lane(p, 3)}; }
[[gnu::always_inline]] inline void store(void *p, V4 v) {
    put(p, 0, v.x);
    put(p, 1, v.y);
    put(p, 2, v.z);
    put(p, 3, v.w);
}
[[gnu::always_inline]] inline uint32_t neg(uint32_t a) { return a ^ SIGN; }
[[gnu::always_inline]] inline bool is_nan(uint32_t a) { return (a & ~SIGN) > 0x7f800000u; }
// max(floor, c): floor when c <= floor, c when c > floor, a NaN c stays a NaN
[[gnu::always_inline]] inline uint32_t at_least(uint32_t floor, uint32_t c) {
    return (is_nan(c) || f_less(floor, c)) ? c : floor;
}

// ---- x87 steps (inputs and outputs are float patterns in memory)

[[gnu::always_inline]] inline uint32_t x87_sine(uint32_t a) {
    uint32_t r;
    __asm__("flds %1\n\tfsin\n\tfstps %0" : "=m"(r) : "m"(a) : "st");   // one x87 slot
    return r;
}
// 4-lane dot product summed in double (each float product is exact there; SSE double, like f_madd, so the x87
// precision setting does not matter), rounded once to float: an exactly zero dot product of float inputs comes out as
// zero or a residue far below 1e-7
[[gnu::always_inline]] inline uint32_t dot4_wide(const V4 &a, const V4 &b) {
    uint32_t r;
    __asm__("cvtss2sd %1,%%xmm0\n\tcvtss2sd %5,%%xmm1\n\tmulsd %%xmm1,%%xmm0\n\t"
            "cvtss2sd %2,%%xmm1\n\tcvtss2sd %6,%%xmm2\n\tmulsd %%xmm2,%%xmm1\n\taddsd %%xmm1,%%xmm0\n\t"
            "cvtss2sd %3,%%xmm1\n\tcvtss2sd %7,%%xmm2\n\tmulsd %%xmm2,%%xmm1\n\taddsd %%xmm1,%%xmm0\n\t"
            "cvtss2sd %4,%%xmm1\n\tcvtss2sd %8,%%xmm2\n\tmulsd %%xmm2,%%xmm1\n\taddsd %%xmm1,%%xmm0\n\t"
            "cvtsd2ss %%xmm0,%%xmm0\n\tmovd %%xmm0,%0"
            : "=r"(r)
            : "m"(a.x), "m"(a.y), "m"(a.z), "m"(a.w), "m"(b.x), "m"(b.y), "m"(b.z), "m"(b.w)
            : "xmm0", "xmm1", "xmm2");
    return r;
}
// angle whose sine is proportional to y and cosine to x (y, x >= 0 here)
[[gnu::always_inline]] inline uint32_t x87_angle(uint32_t y, uint32_t x) {
    uint32_t r;
    __asm__("flds %1\n\tflds %2\n\tfpatan\n\tfstps %0" : "=m"(r) : "m"(y), "m"(x) : "st", "st(1)");   // two slots
    return r;
}
// a^e for a finite a > 0: 2^(e log2 a), the exponent split into integer and fraction
[[gnu::always_inline]] inline uint32_t x87_power(uint32_t a, uint32_t e) {
    uint32_t r;
    __asm__("flds %2\n\t"              // e
            "flds %1\n\t"              // a, e
            "fyl2x\n\t"                // v = e log2 a
            "fld %%st(0)\n\t"          // v, v
            "frndint\n\t"              // n, v
            "fxch %%st(1)\n\t"         // v, n
            "fsub %%st(1), %%st\n\t"   // v - n, n
            "f2xm1\n\t"                // 2^(v-n) - 1, n
            "fld1\n\t"
            "faddp %%st, %%st(1)\n\t"  // 2^(v-n), n
            "fscale\n\t"               // 2^v, n
            "fstp %%st(1)\n\t"         // 2^v
            "fstps %0"
            : "=m"(r) : "m"(a), "m"(e)
            : "st", "st(1)", "st(2)");   // three x87 slots at most (after fld1)
    return r;
}

// ---- vectors and quaternions (x, y, z, w)

[[gnu::always_inline]] inline V4 cross(V4 a, V4 b) {
    return {f_sub(f_mul(a.y, b.z), f_mul(a.z, b.y)), f_sub(f_mul(a.z, b.x), f_mul(a.x, b.z)),
            f_sub(f_mul(a.x, b.y), f_mul(a.y, b.x)), ZERO};
}
[[gnu::always_inline]] inline V4 conj(V4 q) { return {neg(q.x), neg(q.y), neg(q.z), q.w}; }
// Hamilton product a (x) b: the rotation "first b, then a"
[[gnu::always_inline]] inline V4 qmul(V4 a, V4 b) {
    V4 c = cross(a, b);
    return {f_add(f_madd(a.w, b.x, f_mul(b.w, a.x)), c.x), f_add(f_madd(a.w, b.y, f_mul(b.w, a.y)), c.y),
            f_add(f_madd(a.w, b.z, f_mul(b.w, a.z)), c.z),
            f_sub(f_mul(a.w, b.w), f_madd(a.x, b.x, f_madd(a.y, b.y, f_mul(a.z, b.z))))};
}
// lanes 0..2 of v turned by the unit quaternion q: v + w k + u x k with u = (x, y, z), k = 2 (u x v); lane 3 = 0
[[gnu::always_inline]] inline V4 rotate(V4 q, V4 v) {
    V4 k = cross(q, v);
    k = {f_add(k.x, k.x), f_add(k.y, k.y), f_add(k.z, k.z), ZERO};
    V4 m = cross(q, k);
    return {f_add(f_madd(q.w, k.x, v.x), m.x), f_add(f_madd(q.w, k.y, v.y), m.y), f_add(f_madd(q.w, k.z, v.z), m.z),
            ZERO};
}
// v scaled to length 1 (by lanes 0..2), or the fallback copied unchanged when v is too short or has a NaN
[[gnu::always_inline]] inline V4 unit_or(V4 v, V4 fallback) {
    const uint32_t len_sq = f_madd(v.x, v.x, f_madd(v.y, v.y, f_mul(v.z, v.z)));
    if (!f_less(TINY_SQ, len_sq)) return fallback;
    const uint32_t len = f_root(len_sq);
    return {f_div(v.x, len), f_div(v.y, len), f_div(v.z, len), f_div(v.w, len)};
}

// ---- render-settings overrides

[[gnu::always_inline]] inline void set_var(uintptr_t base, uint8_t *own, uint32_t field, uint32_t t, const void *val,
                                           int32_t hold) {
    u3x_ovr_blend(base, t, u3x_rp_rs(base) + field, val, hold, own);
}
[[gnu::always_inline]] inline void drop_var(uintptr_t base, uint8_t *own, uint32_t field) {
    u3x_ovr_release(base, u3x_rp_rs(base) + field, own);
}
// g^2.2: +0 for g = +-0, a NaN for g < 0 or a NaN
[[gnu::always_inline]] inline uint32_t gamma_scale(uint32_t g) {
    if ((g & ~SIGN) == 0) return ZERO;
    if (is_nan(g) || (g & SIGN)) return QNAN;
    return x87_power(g, GAMMA_EXP);
}

// ---- the work of the nine entry points (forwarded to at the end of this part)

[[gnu::always_inline]] inline void do_axis_x(const float *q, float *out) {
    const V4 v = load(q);
    const uint32_t yy = f_mul(v.y, v.y), zz = f_mul(v.z, v.z);
    const uint32_t a = f_sub(F_ONE, f_mul(TWO, f_add(yy, zz)));
    const uint32_t b = f_mul(TWO, f_madd(v.x, v.y, f_mul(v.w, v.z)));
    const uint32_t c = f_mul(TWO, f_sub(f_mul(v.x, v.z), f_mul(v.w, v.y)));
    store(out, {a, b, c, ZERO});
}

[[gnu::always_inline]] inline void do_axis_z(const float *q, float *out) {
    const V4 v = load(q);
    const uint32_t xx = f_mul(v.x, v.x), yy = f_mul(v.y, v.y);
    const uint32_t a = f_mul(TWO, f_madd(v.x, v.z, f_mul(v.w, v.y)));
    const uint32_t b = f_mul(TWO, f_sub(f_mul(v.y, v.z), f_mul(v.w, v.x)));
    const uint32_t c = f_sub(F_ONE, f_mul(TWO, f_add(xx, yy)));
    store(out, {a, b, c, b});
}

[[gnu::always_inline]] inline void do_unit_or(const float *v, const float *fallback, float *out) {
    store(out, unit_or(load(v), load(fallback)));
}

[[gnu::always_inline]] inline void do_look_at(const float *dir, const float *up, float *out) {
    const V4 Z = unit_or(load(dir), {ZERO, F_ONE, ZERO, ZERO});
    const V4 U = unit_or(load(up), {ZERO, ZERO, F_ONE, ZERO});
    const V4 X = unit_or(cross(U, Z), {F_ONE, ZERO, ZERO, ZERO});
    const V4 Y = unit_or(cross(Z, X), {ZERO, F_ONE, ZERO, ZERO});
    // Rotation with columns X, Y, Z to a quaternion. The component with the largest square is found from the
    // diagonal; it is taken as the positive root and the other three follow from off-diagonal sums / differences.
    const uint32_t d0 = X.x, d1 = Y.y, d2 = Z.z;
    const uint32_t trace = f_add(f_add(d0, d1), d2);
    const uint32_t w_dx = f_sub(Y.z, Z.y), w_dy = f_sub(Z.x, X.z), w_dz = f_sub(X.y, Y.x);   // 4w * (x, y, z)
    const uint32_t s_xy = f_add(Y.x, X.y), s_xz = f_add(Z.x, X.z), s_yz = f_add(Z.y, Y.z);   // 4x y, 4x z, 4y z
    V4 q;
    if (f_less(ZERO, trace)) {
        const uint32_t r = f_root(f_add(F_ONE, trace));
        const uint32_t s = f_add(r, r);
        q = {f_div(w_dx, s), f_div(w_dy, s), f_div(w_dz, s), f_mul(r, HALF)};
    } else {
        int i = 0;
        uint32_t big = d0;
        if (f_less(big, d1)) { i = 1; big = d1; }
        if (f_less(big, d2)) i = 2;
        if (i == 0) {
            const uint32_t r = f_root(f_sub(f_sub(f_add(F_ONE, d0), d1), d2));
            const uint32_t s = f_add(r, r);
            q = {f_mul(r, HALF), f_div(s_xy, s), f_div(s_xz, s), f_div(w_dx, s)};
        } else if (i == 1) {
            const uint32_t r = f_root(f_sub(f_sub(f_add(F_ONE, d1), d0), d2));
            const uint32_t s = f_add(r, r);
            q = {f_div(s_xy, s), f_mul(r, HALF), f_div(s_yz, s), f_div(w_dy, s)};
        } else {
            const uint32_t r = f_root(f_sub(f_sub(f_add(F_ONE, d2), d0), d1));
            const uint32_t s = f_add(r, r);
            q = {f_div(s_xz, s), f_div(s_yz, s), f_mul(r, HALF), f_div(w_dz, s)};
        }
    }
    store(out, q);
}

[[gnu::always_inline]] inline void do_slerp(const float *q0, const float *q1, uint32_t t_bits, float *out) {
    const V4 a = load(q0);
    V4 b = load(q1);
    uint32_t d = dot4_wide(a, b);
    if (f_less(d, NEG_TINY_DOT)) {   // an exact 0 (and any rounding residue near it) keeps q1 as it is
        b = {neg(b.x), neg(b.y), neg(b.z), neg(b.w)};
        d = neg(d);
    }
    const uint32_t rest = f_sub(F_ONE, t_bits);
    uint32_t wa = rest, wb = t_bits;                    // linear blend
    if (f_less(d, LINEAR_FROM)) {                       // sine blend: theta = arccos d, sin theta = sqrt((1-d)(1+d))
        const uint32_t sin_th = f_root(f_mul(f_sub(F_ONE, d), f_add(F_ONE, d)));
        const uint32_t th = x87_angle(sin_th, d);
        wa = f_div(x87_sine(f_mul(rest, th)), sin_th);
        wb = f_div(x87_sine(f_mul(t_bits, th)), sin_th);
    }
    store(out, {f_madd(wa, a.x, f_mul(wb, b.x)), f_madd(wa, a.y, f_mul(wb, b.y)), f_madd(wa, a.z, f_mul(wb, b.z)),
                f_madd(wa, a.w, f_mul(wb, b.w))});
}

[[gnu::always_inline]] inline void do_frame_world(uintptr_t base, uint8_t *frame, float *out) {
    u3x_frame_parent(base, frame);
    const V4 P = load(frame + 0x20), Q = load(frame + 0x30), L = load(frame + 0x40), R = load(frame + 0x50);
    const V4 m = rotate(Q, L);
    store(out, {f_add(P.x, m.x), f_add(P.y, m.y), f_add(P.z, m.z), f_add(P.w, L.w)});
    store(out + 4, qmul(Q, R));
}

[[gnu::always_inline]] inline void do_frame_local_pos(uint8_t *frame, const float *p) {
    const V4 P = load(frame + 0x20), Q = load(frame + 0x30), v = load(p);
    const V4 d = {f_sub(v.x, P.x), f_sub(v.y, P.y), f_sub(v.z, P.z), f_sub(v.w, P.w)};
    V4 l = rotate(conj(Q), d);
    l.w = f_add(d.w, f_sub(l.z, d.z));
    store(frame + 0x40, l);
}

[[gnu::always_inline]] inline void do_frame_local_rot(uint8_t *frame, const float *q) {
    store(frame + 0x50, qmul(conj(load(frame + 0x30)), load(q)));
}

[[gnu::always_inline]] inline void do_render_vars(uintptr_t base, uint8_t *own) {
    const uint8_t *W = reinterpret_cast<const uint8_t *>(base + FILM_WRITER);
    // Every value handed over by pointer lives in its own slot here until the function returns.
    uint32_t one = F_ONE, zero = ZERO;

    // Part 1: colour and fog
    uint32_t col_a[3], col_b[3], gam[4];
    if (rd<uint8_t>(own, 0x1bf) == 0 || at<uint8_t>(base + DEBUG_OFF) != 0) {
        drop_var(base, own, 0x898);
        drop_var(base, own, 0x240);
        drop_var(base, own, 0x244);
        drop_var(base, own, 0x250);
        drop_var(base, own, 0x230);
        drop_var(base, own, 0x234);
        drop_var(base, own, 0x238);
        drop_var(base, own, 0x00c);
        drop_var(base, own, 0x000);
        drop_var(base, own, 0x004);
        drop_var(base, own, 0x008);
        drop_var(base, own, 0x880);
        drop_var(base, own, 0x884);
        drop_var(base, own, 0x888);
        drop_var(base, own, 0xba4);
        drop_var(base, own, 0x04c);
        drop_var(base, own, 0x08c);
        drop_var(base, own, 0x0cc);
    } else {
        const uint32_t t_sat = rd<uint32_t>(W, 0x1e94), t_fog = rd<uint32_t>(W, 0x1e98);
        set_var(base, own, 0x898, t_sat, &one, HOLD_SHORT);
        set_var(base, own, 0x240, t_fog, &one, HOLD_SHORT);
        set_var(base, own, 0x244, t_fog, &one, HOLD_SHORT);
        set_var(base, own, 0x250, t_fog, &one, HOLD_SHORT);
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t o = 4 * k;
            col_a[k] = at_least(ZERO, f_madd(rd<uint32_t>(W, 0x1e9c + o), K_POINT2, rd<uint32_t>(W, 0x1f94 + o)));
            col_b[k] = at_least(ZERO, f_madd(rd<uint32_t>(W, 0x1eac + o), K_POINT4, rd<uint32_t>(W, 0x1fa0 + o)));
            set_var(base, own, 0x230 + 4 * k, F_ONE, &col_a[k], HOLD_LONG);
            set_var(base, own, 0x000 + 4 * k, F_ONE, &col_b[k], HOLD_LONG);
        }
        set_var(base, own, 0x00c, F_ONE, W + 0x1ea8, HOLD_LONG);
        set_var(base, own, 0x880, F_ONE, W + 0x1eb8, HOLD_LONG);
        set_var(base, own, 0x884, F_ONE, W + 0x1ebc, HOLD_LONG);
        set_var(base, own, 0x888, F_ONE, W + 0x1ec0, HOLD_LONG);
        const uint32_t g = gamma_scale(rd<uint32_t>(W, 0x1ec4));
        for (uint32_t k = 0; k < 4; ++k) gam[k] = f_mul(rd<uint32_t>(W, 0x1ec8 + 4 * k), g);
        set_var(base, own, 0xba4, F_ONE, &gam[0], HOLD_LONG);
        set_var(base, own, 0x04c, F_ONE, &gam[1], HOLD_LONG);
        set_var(base, own, 0x08c, F_ONE, &gam[2], HOLD_LONG);
        set_var(base, own, 0x0cc, F_ONE, &gam[3], HOLD_LONG);
    }

    // Part 2: depth of field
    uint32_t near_end, far_start, far_end, amount;
    if (rd<int32_t>(W, 0x1fb8) == 0) {
        drop_var(base, own, 0x900);
        drop_var(base, own, 0x904);
        drop_var(base, own, 0x908);
        drop_var(base, own, 0x90c);
        drop_var(base, own, 0x8f0);
        drop_var(base, own, 0x8f4);
        drop_var(base, own, 0x8f8);
        drop_var(base, own, 0x8fc);
        return;
    }
    const uint32_t f1 = rd<uint32_t>(W, 0x1fbc), f2 = rd<uint32_t>(W, 0x1fc0);
    const uint32_t a1 = f_div(f_mul(f1, f1), NINE), a2 = f_div(f_mul(f2, f2), NINE);
    near_end = at_least(NEAR_MIN, f_sub(a1, a2));
    far_start = f_add(a1, a2);
    far_end = f_add(far_start, at_least(F_ONE, f_mul(TWO, f_add(far_start, near_end))));
    uint32_t r = f_div(f_sub(far_start, TWENTY), FORTY);
    if (!f_less(ZERO, r)) r = ZERO;   // also a NaN
    else if (f_less(F_ONE, r)) r = F_ONE;
    amount = f_sub(F_ONE, f_mul(K_POINT6, r));
    set_var(base, own, 0x900, F_ONE, &zero, HOLD_LONG);
    set_var(base, own, 0x904, F_ONE, &near_end, HOLD_LONG);
    set_var(base, own, 0x908, F_ONE, &far_start, HOLD_LONG);
    set_var(base, own, 0x90c, F_ONE, &far_end, HOLD_LONG);
    set_var(base, own, 0x8f0, F_ONE, &one, HOLD_LONG);
    set_var(base, own, 0x8f4, F_ONE, &zero, HOLD_LONG);
    set_var(base, own, 0x8f8, F_ONE, &zero, HOLD_LONG);
    set_var(base, own, 0x8fc, F_ONE, &amount, HOLD_LONG);
}

}  // namespace film_maths

// ---------------------------------------------------------------------------------------------------------------------

extern "C" U3X_FN void u3x_rp_axis_x(const float *q, float *out) { film_maths::do_axis_x(q, out); }
extern "C" U3X_FN void u3x_rp_axis_z(const float *q, float *out) { film_maths::do_axis_z(q, out); }
extern "C" U3X_FN void u3x_rp_unit_or(const float *v, const float *fallback, float *out) {
    film_maths::do_unit_or(v, fallback, out);
}
extern "C" U3X_FN void u3x_rp_look_at(const float *dir, const float *up, float *out) {
    film_maths::do_look_at(dir, up, out);
}
extern "C" U3X_FN void u3x_rp_slerp(const float *q0, const float *q1, uint32_t t_bits, float *out) {
    film_maths::do_slerp(q0, q1, t_bits, out);
}
extern "C" U3X_FN void u3x_rp_frame_world(uintptr_t base, uint8_t *frame, float *out) {
    film_maths::do_frame_world(base, frame, out);
}
extern "C" U3X_FN void u3x_rp_frame_local_pos(uint8_t *frame, const float *p) {
    film_maths::do_frame_local_pos(frame, p);
}
extern "C" U3X_FN void u3x_rp_frame_local_rot(uint8_t *frame, const float *q) {
    film_maths::do_frame_local_rot(frame, q);
}
extern "C" U3X_FN void u3x_rp_render_vars(uintptr_t base, uint8_t *own) { film_maths::do_render_vars(base, own); }
