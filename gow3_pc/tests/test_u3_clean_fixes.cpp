// test_u3_clean_fixes.cpp: unit tests for the U3 gameplay/stability fix helpers and trampoline builder.
#include "u3fix/code_emit.h"
#include "u3fix/u3fix_hook.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>

namespace {

bool approx(float a, float b, float eps = 1e-5f) {
    return std::fabs(a - b) <= eps;
}

#if defined(__x86_64__) || defined(_M_X64)
__attribute__((sysv_abi)) void sample_ctx_cb(u3fix::CpuContext *ctx) {
    assert(ctx->rdi == 0x1122334455667788ull);
    assert(ctx->rsi == 0xfeedfacecafebeefull);
    assert(approx(ctx->xmm[0][0], 3.5f));
    assert(approx(ctx->xmm[1][0], -7.25f));
    ctx->rax = ctx->rdi ^ ctx->rsi;
    ctx->xmm[0][0] = ctx->xmm[0][0] + ctx->xmm[1][0];
}

void test_stub_builder_live() {
    auto dummy_image = std::make_unique<unsigned char[]>(64);
    unsigned char *page = u3fix::stub_page_near(dummy_image.get(), 64);
    assert(page != nullptr);

    u3fix::StubBuilder sb(page);
    sb.emit_context_call(&sample_ctx_cb);
    sb.ret();
    assert(sb.ok());
    assert(u3fix::finish_stub(page));

    using Fn = uint64_t(__attribute__((sysv_abi)) *)(uint64_t, uint64_t, float, float);
    auto fn = reinterpret_cast<Fn>(page);
    const uint64_t out = fn(0x1122334455667788ull, 0xfeedfacecafebeefull, 3.5f, -7.25f);
    assert(out == (0x1122334455667788ull ^ 0xfeedfacecafebeefull));
}
#else
void test_stub_builder_live() {}
#endif

void test_reticle_query_state() {
    u3fix::ReticleQueryState s{};
    assert(s.update(-1) == -1);
    assert(s.update(42) == 42);
    for (int i = 0; i < u3fix::ReticleQueryState::kMaxStaleFrames; ++i) {
        assert(s.update(-1) == 42);
    }
    assert(s.update(-1) == -1);
    assert(s.update(0) == 0);
    assert(s.update(-1) == 0);
}

void test_aim_assist_30hz() {
    const float tpos[4] = {10.0f, 2.0f, -5.0f, 1.0f};
    const float tvel[4] = {30.0f, 0.0f, -15.0f, 0.0f};
    const float cpos[4] = {1.0f, 2.0f, 3.0f, 1.0f};
    const float cprev[4] = {0.75f, 2.0f, 2.5f, 1.0f};
    float tnext[4] = {}, ccur[4] = {}, cnext[4] = {};

    // 30 FPS: horizon == dt, cam_scale == 1.0.
    u3fix::project_aim_assist_30hz(1.0f / 30.0f, tpos, tvel, cpos, cprev, tnext, ccur, cnext);
    assert(approx(tnext[0], 11.0f) && approx(tnext[2], -5.5f));
    assert(approx(ccur[0], 1.0f) && approx(cnext[0], 1.25f) && approx(cnext[2], 3.5f));

    // 120 FPS: horizon clamps to 1/30 s, cam delta scales by 4x.
    u3fix::project_aim_assist_30hz(1.0f / 120.0f, tpos, tvel, cpos, cprev, tnext, ccur, cnext);
    assert(approx(tnext[0], 11.0f) && approx(tnext[2], -5.5f));
    assert(approx(cnext[0], 2.0f) && approx(cnext[2], 5.0f));

    // Zero dt: safe fallback without division by zero.
    u3fix::project_aim_assist_30hz(0.0f, tpos, tvel, cpos, cprev, tnext, ccur, cnext);
    assert(std::isfinite(cnext[0]) && approx(tnext[0], 10.0f));
}

void test_aim_curve_ps3() {
    u3fix::AxisLockParams p{};
    p.enabled = 0;
    p.horiz_min_x = 0.5f;
    p.horiz_max_y = 0.2f;
    p.vert_max_x = 0.2f;
    p.vert_min_y = 0.5f;

    float x = 0.8f, y = 0.1f;
    u3fix::apply_ps3_axis_lock(p, x, y);
    assert(approx(x, 0.8f) && approx(y, 0.1f));

    p.enabled = 1;
    u3fix::apply_ps3_axis_lock(p, x, y);
    assert(approx(x, 0.8f) && approx(y, 0.0f));

    x = -0.15f;
    y = -0.7f;
    u3fix::apply_ps3_axis_lock(p, x, y);
    assert(approx(x, 0.0f) && approx(y, -0.7f));

    x = 0.6f;
    y = 0.6f;
    u3fix::apply_ps3_axis_lock(p, x, y);
    assert(approx(x, 0.6f) && approx(y, 0.6f));

    assert(approx(u3fix::resolve_stick_exponent(1.0f), 1.0f));
    assert(approx(u3fix::resolve_stick_exponent(2.0f), 2.0f));
    assert(approx(u3fix::resolve_stick_exponent(0.0f), 0.65f));
    assert(approx(u3fix::resolve_stick_exponent(9.0f), 0.65f));
    assert(approx(u3fix::resolve_stick_exponent(std::numeric_limits<float>::quiet_NaN()), 0.65f));
}

void test_recoil_fps() {
    const float k30 = 0.25f;
    assert(approx(u3fix::scale_recoil_lerp(k30, 1.0f / 30.0f), k30));
    const float k120 = u3fix::scale_recoil_lerp(k30, 1.0f / 120.0f);
    assert(approx(std::pow(1.0f - k120, 4.0f), 1.0f - k30, 1e-4f));

    // At 120 FPS (12 frames per 100 ms), 1 shot frame + 3 held frames leaves 8 recovery frames = 66.67 ms.
    u3fix::RecoilHoldTracker tracker{};
    const float dt120 = 1.0f / 120.0f;
    tracker.record_shot(0x1000, dt120);
    float total_rec = 0.0f;
    for (int f = 1; f < 12; ++f) {
        total_rec += tracker.consume_recovery_dt(0x1000, dt120);
    }
    assert(approx(total_rec, 2.0f / 30.0f, 1e-4f));

    // At 144 FPS, fractional frame boundary carries exact recovery remainder.
    const float dt144 = 1.0f / 144.0f;
    tracker.record_shot(0x2000, dt144);
    float rec144 = 0.0f;
    for (int f = 1; f < 14; ++f) {
        rec144 += tracker.consume_recovery_dt(0x2000, dt144);
    }
    // 14 frames at 144 Hz = 14/144 s; minus 1/30 s hold = 14/144 - 1/30 s.
    assert(approx(rec144, 14.0f / 144.0f - 1.0f / 30.0f, 1e-4f));
}

void test_spider_job_pairs() {
    unsigned char mgr[0x370] = {};
    const uint64_t settings = 0x1111222233334444ull;
    const uint64_t g0 = 0xaaaa000000000001ull;
    const uint64_t g1 = 0xbbbb000000000002ull;
    std::memcpy(mgr + 0x328, &settings, 8);
    std::memcpy(mgr + 0x330, &g0, 8);
    std::memcpy(mgr + 0x338, &g1, 8);

    u3fix::populate_spider_job_pairs(mgr, 2);
    uint64_t out[4] = {};
    std::memcpy(out, mgr + 0x340, sizeof(out));
    assert(out[0] == g0 && out[1] == settings);
    assert(out[2] == g1 && out[3] == settings);
}

void test_joint_transform_guard() {
    float last[3] = {};
    bool has_last = false;
    float valid[12] = {1.0f, 2.0f, 3.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f};
    assert(!u3fix::sanitize_joint_transform(valid, last, &has_last));
    assert(has_last && approx(last[0], 1.0f) && approx(last[1], 2.0f) && approx(last[2], 3.0f));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    float broken[12] = {nan, 5.0f, 6.0f, nan, 0.0f, 0.0f, 0.0f, 4.0f, nan, 1.0f, 1.0f, 0.0f};
    assert(u3fix::sanitize_joint_transform(broken, last, &has_last));
    assert(approx(broken[0], 1.0f) && approx(broken[1], 2.0f) && approx(broken[2], 3.0f));
    assert(approx(broken[4], 0.0f) && approx(broken[7], 1.0f));
    assert(approx(broken[8], 1.0f) && approx(broken[9], 1.0f) && approx(broken[10], 1.0f));

    float zero_q[12] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f};
    assert(u3fix::sanitize_joint_transform(zero_q, last, &has_last));
    assert(approx(zero_q[7], 1.0f));
}

void test_utf8_truncation() {
    char out[16] = {};
    assert(u3fix::copy_utf8_truncated(out, 6, "abcdefgh") == 5);
    assert(std::strcmp(out, "abcde") == 0);

    // Three 3-byte Japanese characters ("あいう" = 9 bytes). Cap 8 -> 7 bytes max -> truncates cleanly to 6 bytes.
    const char jp[] = "\xe3\x81\x82\xe3\x81\x84\xe3\x81\x86";
    assert(u3fix::copy_utf8_truncated(out, 8, jp) == 6);
    assert(std::strcmp(out, "\xe3\x81\x82\xe3\x81\x84") == 0);

    // Exact boundary fit (cap 7 -> 6 bytes max -> 6 bytes).
    assert(u3fix::copy_utf8_truncated(out, 7, jp) == 6);
    assert(std::strcmp(out, "\xe3\x81\x82\xe3\x81\x84") == 0);

    // Cap smaller than first multibyte character -> empty valid string.
    assert(u3fix::copy_utf8_truncated(out, 3, jp) == 0);
    assert(out[0] == '\0');
}

void test_sudden_death_fade() {
    const int rates[] = {30, 40, 41, 60, 120, 144, 240};
    for (int fps : rates) {
        const float k = 10.0f / static_cast<float>(fps);
        const float rest = 1.0f - k;
        float v = 0.0f;
        for (int step = 0; step < 5000 && v < 1.0f; ++step) {
            v = u3fix::blend_fade_step(k, rest, 1.0f, v);
        }
        assert(v == 1.0f);
    }
    assert(u3fix::blend_fade_step(0.0f, 1.0f, 1.0f, 0.5f) == 0.5f);
    assert(u3fix::blend_fade_step(1.0f, 0.0f, 1.0f, 0.2f) == 1.0f);
}

void test_phase_snapshot_cadence() {
    assert(!u3fix::should_throttle_phase_snapshot(1000, 1085, 0));  // clean
    assert(!u3fix::should_throttle_phase_snapshot(1000, 0, 1));     // initial send
    assert(u3fix::should_throttle_phase_snapshot(1000, 1090, 1));   // elapsed 0
    assert(u3fix::should_throttle_phase_snapshot(1009, 1090, 1));   // elapsed 9 (< 10)
    assert(!u3fix::should_throttle_phase_snapshot(1010, 1090, 1));  // elapsed 10 (>= 10)
    // Signed wraparound across INT32_MAX.
    const int32_t last_sent = INT32_MAX - 3;
    const int32_t next_send = static_cast<int32_t>(static_cast<uint32_t>(last_sent) + 0x5au);
    const int32_t now_early = static_cast<int32_t>(static_cast<uint32_t>(last_sent) + 5u);
    const int32_t now_ready = static_cast<int32_t>(static_cast<uint32_t>(last_sent) + 10u);
    assert(u3fix::should_throttle_phase_snapshot(now_early, next_send, 1));
    assert(!u3fix::should_throttle_phase_snapshot(now_ready, next_send, 1));
}

}  // namespace

int main() {
    test_stub_builder_live();
    test_reticle_query_state();
    test_aim_assist_30hz();
    test_aim_curve_ps3();
    test_recoil_fps();
    test_spider_job_pairs();
    test_joint_transform_guard();
    test_utf8_truncation();
    test_sudden_death_fade();
    test_phase_snapshot_cadence();
    std::puts("u3-clean-fixes-test: all tests passed");
    return 0;
}
