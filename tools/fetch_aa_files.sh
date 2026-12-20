#!/usr/bin/env bash
# tools/fetch_aa_files.sh [dlss] [amd] [fsr4] - downloads what DLAA and FSR 4 need (in-game menu -> Image); none of
# it is kept in this repository. Default: dlss amd (the Windows package); the Linux package takes fsr4.
#
#   dlss  NVIDIA's DLSS SDK 310.9.16 (github.com/NVIDIA/DLSS; its LICENSE.txt applies): the headers,
#         nvsdk_ngx_s.lib and nvngx_dlss.dll go to downloads/dlss-sdk-310.9.16. Visual Studio's C++
#         tools (2022 or 2026, any edition or the Build Tools) then build gow3_pc/gpu/dlss_bridge,
#         and gow3_dlss.dll and nvngx_dlss.dll are put in gow3_pc/out next to the runtime (~63 MB).
#   amd   AMD's FSR 4 for Vulkan (AMD FSR SDK 2.4.0, github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK; the two DLLs
#         are under the MIT license in its docs/license.md): amd_fidelityfx_loader_vk.dll and
#         amd_fidelityfx_upscaler_vk.dll (signed by AMD, checked by SHA-256) go to gow3_pc/out next to the runtime
#         (~36 MB), and the license to downloads/fsr-sdk-2.4.0. Windows only: AMD ships no other build.
#   fsr4  The FSR 4 v07 INT8 model files (built by Q2RTX, github.com/FireBurn/Q2RTX, from the FSR 4 source that AMD
#         published under the MIT license; see their LICENSE-FSR4-v07.txt) go to gow3_pc/fsr4_shaders (~25 MB).
#         The Linux package ships them; macOS cannot run them (MoltenVK has no VK_KHR_compute_shader_derivatives).
# A file that is already there is not downloaded again.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
parts=${*:-dlss amd}

download() {   # download <url> <file>, by way of <file>.part so a broken download never counts
    local url=$1 file=$2
    [[ -s $file ]] && return 0
    mkdir -p -- "$(dirname -- "$file")"
    curl -fsSL --retry 3 -o "$file.part" "$url"
    mv -- "$file.part" "$file"
}

get_dlss() {
    local version=310.9.16
    local sdk=downloads/dlss-sdk-$version
    local from=https://raw.githubusercontent.com/NVIDIA/DLSS/v$version
    local name
    for name in nvsdk_ngx nvsdk_ngx_defs nvsdk_ngx_defs_dlssd nvsdk_ngx_defs_dlssg nvsdk_ngx_defs_vk \
        nvsdk_ngx_helpers nvsdk_ngx_helpers_cuda nvsdk_ngx_helpers_d3d nvsdk_ngx_helpers_dlssd \
        nvsdk_ngx_helpers_dlssd_cuda nvsdk_ngx_helpers_dlssd_d3d nvsdk_ngx_helpers_dlssd_vk \
        nvsdk_ngx_helpers_dlssg nvsdk_ngx_helpers_dlssg_d3d nvsdk_ngx_helpers_dlssg_vk nvsdk_ngx_helpers_vk \
        nvsdk_ngx_loader nvsdk_ngx_params nvsdk_ngx_params_dlssd nvsdk_ngx_params_dlssg \
        nvsdk_ngx_standalone_common nvsdk_ngx_standalone_cuda nvsdk_ngx_vk; do
        download "$from/include/$name.h" "$sdk/include/$name.h"
    done
    for name in LICENSE.txt lib/Windows_x86_64/x64/nvsdk_ngx_s.lib lib/Windows_x86_64/rel/nvngx_dlss.dll; do
        download "$from/$name" "$sdk/$name"
    done

    # The bridge is built with MSVC. It gets the Vulkan headers by themselves, copied from MSYS2's
    # CLANG64 tree (MSVC must not see that tree's C library headers).
    local msys=${MSYS2_ROOT:-/c/msys64}
    msys=${msys%/}   # GitHub's runner has MSYS2 at "/", and "//clang64" would be a network path
    mkdir -p downloads/vulkan-include
    cp -r "$msys/clang64/include/vulkan" "$msys/clang64/include/vk_video" downloads/vulkan-include/

    # CMake: Visual Studio's own when vswhere finds an installation with the C++ tools, else one on
    # PATH. The generator goes by the Visual Studio version (GitHub's windows-latest has had both).
    local cmake generator="Visual Studio 17 2022"
    cmake=$(command -v cmake.exe || true)
    local vswhere="/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"
    if [[ -x $vswhere ]]; then
        local query=(-latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64)
        local install major
        install=$("$vswhere" "${query[@]}" -property installationPath | tr -d '\r')
        major=$("$vswhere" "${query[@]}" -property installationVersion | tr -d '\r')
        major=${major%%.*}
        if [[ $major == 18 ]]; then
            generator="Visual Studio 18 2026"
        fi
        if [[ -n $install ]]; then
            local bundled
            bundled="$(cygpath -u "$install")/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
            [[ -x $bundled ]] && cmake=$bundled
        fi
    fi
    if [[ -z $cmake || ! -x $cmake ]]; then
        echo "No MSVC (Visual Studio Build Tools) found: DLSS bridge not built" >&2
        exit 1
    fi
    local here
    here=$(cygpath -w "$PWD")
    "$cmake" -S "$here\\gow3_pc\\gpu\\dlss_bridge" -B "$here\\gow3_pc\\out\\dlss-bridge" -G "$generator" -A x64 \
        -DDLSS_SDK_ROOT="$here\\downloads\\dlss-sdk-$version" -DVULKAN_INCLUDE="$here\\downloads\\vulkan-include" \
        > /dev/null
    "$cmake" --build "$here\\gow3_pc\\out\\dlss-bridge" --config Release > /dev/null
    cp gow3_pc/out/dlss-bridge/Release/gow3_dlss.dll "$sdk/lib/Windows_x86_64/rel/nvngx_dlss.dll" gow3_pc/out/
    echo "DLSS: gow3_pc/out/gow3_dlss.dll and nvngx_dlss.dll ($version)"
}

get_amd() {
    local sdk=downloads/fsr-sdk-2.4.0
    local from=https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v2.4.0
    local name sum
    download "$from/docs/license.md" "$sdk/license.md"
    for name in amd_fidelityfx_loader_vk.dll:38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9 \
        amd_fidelityfx_upscaler_vk.dll:4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7; do
        sum=${name#*:}
        name=${name%%:*}
        download "$from/Kits/FidelityFX/signedbin/$name" "$sdk/bin/$name"
        if [[ $(sha256sum "$sdk/bin/$name" | cut -d' ' -f1) != "$sum" ]]; then
            echo "$name is not the file of AMD FSR SDK 2.4.0 (SHA-256 differs)" >&2
            rm -f -- "$sdk/bin/$name"
            exit 1
        fi
        mkdir -p gow3_pc/out
        cp "$sdk/bin/$name" gow3_pc/out/
    done
    echo "FSR 4 (AMD): gow3_pc/out/amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll (SDK 2.4.0)"
}

get_fsr4() {
    local commit=ae8d628fae208813172446d1e49ed94150b04658
    local from=https://raw.githubusercontent.com/FireBurn/Q2RTX/$commit/baseq2/fsr4_shaders
    local dest=gow3_pc/fsr4_shaders
    local model=fsr4_model_v07_i8_native preset tier pass file
    local files=(LICENSE-FSR4-v07.txt rcas.spv fsr4_rcas.spv spd_auto_exposure.spv "${model}_pre.spv" "${model}_post.spv")
    # Native AA, and the upscaling models a render resolution below the output picks by its scale (1.5 Quality,
    # 1.7 Balanced, 2 Performance, more Ultra Performance); the 1080 and 2160 output tiers.
    for preset in native quality balanced performance ultraperf; do
        model=fsr4_model_v07_i8_$preset
        files+=("${model}_initializers.bin" "${model}_pre_weights.bin" "${model}_shader_manifest.json")
        for tier in 1080 2160; do
            files+=("${model}_${tier}_pre.spv" "${model}_${tier}_post.spv")
            for pass in $(seq 1 12); do
                files+=("${model}_${tier}_pass${pass}.spv")
            done
        done
    done
    for file in "${files[@]}"; do
        download "$from/$file" "$dest/$file"
    done
    echo "FSR 4 (model files): ${#files[@]} files in $dest"
}

# the plain downloads first: a DLSS bridge that cannot be built (no MSVC) stops the script
[[ $parts == *amd* ]] && get_amd
[[ $parts == *fsr4* ]] && get_fsr4
[[ $parts == *dlss* ]] && get_dlss
exit 0
