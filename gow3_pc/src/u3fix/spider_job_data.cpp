// Uncharted 3 1.02: populate SpiderManagerNet's flocking job data pairs after group allocation.
//
// The base SpiderManager group allocator fills the per-group {group_block, settings} job-data pairs
// at [this+0x340+0x10*i] / [this+0x348+0x10*i]. SpiderManagerNet allocates the same settings and
// group blocks but never writes those pairs, so the remote-spider (Creepy Crawler) flocking job
// dereferences null and crashes every player in the match. Populate up to 2 pairs in the allocator
// epilogue matching the base class. GOW3_U3_SPIDER_JOB_DATA=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// End of SpiderManagerNet group allocation loop + 11-byte epilogue (at +17)
constexpr unsigned char kSite[] = {
    0xc3, 0x49, 0x8b, 0x07, 0x4c, 0x89, 0xff, 0xff, 0x90, 0x48, 0x03, 0x00, 0x00, 0x39,
    0xc3, 0x7c, 0x85, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
constexpr unsigned kEpilogueOffset = 17;
constexpr unsigned kEpilogueLen = 11;

std::atomic<uint64_t> g_populated{0};
static_assert(sizeof(std::atomic<uint64_t>) == 8 && std::atomic<uint64_t>::is_always_lock_free);

}  // namespace

bool install_spider_job_data(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_SPIDER_JOB_DATA");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    static constexpr unsigned char kHead[] = {
        0x85, 0xdb,                                     // test ebx, ebx
        0x7e, 0x43,                                     // jle done (+67)
        0x83, 0xfb, 0x02,                               // cmp ebx, 2
        0x7f, 0x3e,                                     // jg done (+62)
        0x31, 0xc9,                                     // xor ecx, ecx
        0x49, 0x8b, 0x94, 0xcf, 0x30, 0x03, 0x00, 0x00, // loop: mov rdx, [r15+rcx*8+0x330]
        0x48, 0x89, 0xce,                               // mov rsi, rcx
        0x48, 0xc1, 0xe6, 0x04,                         // shl rsi, 4
        0x49, 0x89, 0x94, 0x37, 0x40, 0x03, 0x00, 0x00, // mov [r15+rsi+0x340], rdx
        0x49, 0x8b, 0x97, 0x28, 0x03, 0x00, 0x00,       // mov rdx, [r15+0x328]
        0x49, 0x89, 0x94, 0x37, 0x48, 0x03, 0x00, 0x00, // mov [r15+rsi+0x348], rdx
        0xff, 0xc1,                                     // inc ecx
        0x39, 0xd9,                                     // cmp ecx, ebx
        0x7c, 0xd4,                                     // jl loop (-44)
        0x50,                                           // push rax
        0x48, 0xb8};                                    // mov rax, &g_populated (8 bytes follow)

    static constexpr unsigned char kTail[] = {
        0xf0, 0x48, 0xff, 0x00,                         // lock inc qword [rax]
        0x58,                                           // pop rax
        0x48, 0x83, 0xc4, 0x08,                         // done: add rsp, 8
        0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};      // pop rbx; pop r14; pop r15; pop rbp; ret

    unsigned n = 0;
    std::memcpy(stub + n, kHead, sizeof(kHead));
    n += sizeof(kHead);
    const uint64_t count_addr = reinterpret_cast<uint64_t>(&g_populated);
    std::memcpy(stub + n, &count_addr, 8);
    n += 8;
    std::memcpy(stub + n, kTail, sizeof(kTail));

    const uint64_t epilogue = at + kEpilogueOffset;
    if (!finish_stub(stub) || !jump_to(image, epilogue, kEpilogueLen, stub)) return false;
    std::printf("Uncharted 3: SpiderManagerNet populates flocking job data (%#llx, "
                "GOW3_U3_SPIDER_JOB_DATA=0: off)\n",
                static_cast<unsigned long long>(epilogue));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
