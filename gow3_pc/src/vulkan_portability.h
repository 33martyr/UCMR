// vulkan_portability.h - what an instance and a device of the runtime's own small Vulkan programs (vulkan_smoke.cpp,
// tools/gpu_capabilities.cpp) need on macOS, where the Vulkan driver is MoltenVK, a "portability" driver: the loader
// lists such drivers only to an instance that enables VK_KHR_portability_enumeration and sets its flag, and a device
// that names VK_KHR_portability_subset must have it enabled. Nothing on the other systems. (The game's renderer does
// the same in vk_platform.cpp / vk_instance.cpp.) The package's MoltenVK is the manifest MoltenVK_icd.json next to the
// program; a driver the caller named (the launcher, the tests) is kept.
#pragma once
#include <vulkan/vulkan.h>

#include <cstring>
#include <vector>
#ifdef __APPLE__
#include <climits>
#include <cstdlib>
#include <mach-o/dyld.h>   // _NSGetExecutablePath
#include <string>
#include <unistd.h>
#endif

// adds the instance extension and flag where the loader offers them; `names` must outlive vkCreateInstance
inline void vulkan_portability_instance(VkInstanceCreateInfo &create, std::vector<const char *> &names) {
#ifdef __APPLE__
    char self[PATH_MAX], real[PATH_MAX];
    uint32_t size = sizeof self;
    if (!std::getenv("VK_DRIVER_FILES") && !std::getenv("VK_ICD_FILENAMES") && _NSGetExecutablePath(self, &size) == 0 &&
        ::realpath(self, real)) {
        std::string manifest(real);
        manifest = manifest.substr(0, manifest.find_last_of('/') + 1) + "MoltenVK_icd.json";
        if (::access(manifest.c_str(), R_OK) == 0) ::setenv("VK_DRIVER_FILES", manifest.c_str(), 0);
    }
    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> offered(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, offered.data());
    for (const VkExtensionProperties &e : offered)
        if (!std::strcmp(e.extensionName, "VK_KHR_portability_enumeration")) {
            names.push_back("VK_KHR_portability_enumeration");
            create.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
        }
    create.enabledExtensionCount = static_cast<uint32_t>(names.size());
    create.ppEnabledExtensionNames = names.empty() ? nullptr : names.data();
#else
    (void)create;
    (void)names;
#endif
}

// enables the device's portability subset where it has one; `names` must outlive vkCreateDevice
inline void vulkan_portability_device(VkPhysicalDevice device, VkDeviceCreateInfo &create, std::vector<const char *> &names) {
#ifdef __APPLE__
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> offered(count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, offered.data());
    for (const VkExtensionProperties &e : offered)
        if (!std::strcmp(e.extensionName, "VK_KHR_portability_subset")) names.push_back("VK_KHR_portability_subset");
    create.enabledExtensionCount = static_cast<uint32_t>(names.size());
    create.ppEnabledExtensionNames = names.empty() ? nullptr : names.data();
#else
    (void)device;
    (void)create;
    (void)names;
#endif
}
