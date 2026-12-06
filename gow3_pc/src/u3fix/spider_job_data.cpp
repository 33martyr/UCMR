// spider_job_data.cpp: populate SpiderManagerNet flocking job-data pairs after group allocation.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

void populate_spider_job_pairs(unsigned char *manager, int32_t group_count) {
    if (!manager || group_count <= 0) return;
    const int32_t clamped = group_count > 2 ? 2 : group_count;
    uint64_t settings_ptr = 0;
    std::memcpy(&settings_ptr, manager + 0x328, sizeof(settings_ptr));
    for (int32_t i = 0; i < clamped; ++i) {
        uint64_t group_ptr = 0;
        std::memcpy(&group_ptr, manager + 0x330 + static_cast<size_t>(i) * 8, sizeof(group_ptr));
        const size_t pair_off = 0x340 + static_cast<size_t>(i) * 16;
        std::memcpy(manager + pair_off, &group_ptr, sizeof(group_ptr));
        std::memcpy(manager + pair_off + 8, &settings_ptr, sizeof(settings_ptr));
    }
}

namespace {

// End of SpiderManagerNet's group-allocation loop followed by its 11-byte epilogue at +17.
constexpr unsigned char kSpiderLoopEnd[] = {
    0xc3,                                            // ret (previous block)
    0x49, 0x8b, 0x07,                                // mov rax, [r15]
    0x4c, 0x89, 0xff,                                // mov rdi, r15
    0xff, 0x90, 0x48, 0x03, 0x00, 0x00,              // call [rax + 0x348]
    0x39, 0xc3,                                      // cmp ebx, eax
    0x7c, 0x85,                                      // jl loop
    0x48, 0x83, 0xc4, 0x08,                          // add rsp, 8
    0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3,        // pop rbx; pop r14; pop r15; pop rbp; ret
};

constexpr uint64_t kEpilogueOffset = 17;
constexpr unsigned kEpilogueLength = 11;

__attribute__((sysv_abi)) void spider_epilogue_callback(CpuContext *ctx) {
    auto *manager = reinterpret_cast<unsigned char *>(ctx->r15);
    const int32_t count = static_cast<int32_t>(ctx->rbx & 0xffffffffu);
    populate_spider_job_pairs(manager, count);
}

}  // namespace

bool install_spider_job_data(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSpiderLoopEnd, sizeof(kSpiderLoopEnd));
    if (at == kNotFound) return false;

    const uint64_t epilogue = at + kEpilogueOffset;
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    sb.emit_context_call(&spider_epilogue_callback);
    sb.emit_bytes(image + epilogue, kEpilogueLength);

    if (!sb.ok() || !finish_stub(stub) || !jump_to(image, epilogue, kEpilogueLength, stub)) return false;

    std::printf("Uncharted 3: SpiderManagerNet populates flocking job pairs (%#llx)\n",
                static_cast<unsigned long long>(epilogue));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
