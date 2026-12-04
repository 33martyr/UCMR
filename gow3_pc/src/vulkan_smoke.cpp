/* Independent backend smoke test: command submission and readback, no game graphics. C++ with a C name (probe.cpp
 * calls it); macOS's portability driver (MoltenVK) through vulkan_portability.h. */
#include <vulkan/vulkan.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "vulkan_portability.h"
#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
    fprintf(stderr, "Vulkan: %s returned %d\n", #call, r); exit(1); } } while (0)

/* gow3 3 Dec 2026: the game's buffer arenas on a driver without sparse binding (MoltenVK): ordinary buffers with
 * all their memory and a device address; one is written, copied into a second at an offset (an arena merge) and read
 * back through `readback` (4096 bytes, host-visible). */
static bool arena_check(VkPhysicalDevice physical, VkDevice device, VkQueue queue, VkCommandPool pool,
                        VkBuffer readback, VkDeviceMemory readback_memory) {
    VkPhysicalDeviceMemoryProperties memory; vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    const VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkBuffer buffers[2]; VkDeviceMemory memories[2]; VkDeviceAddress addresses[2];
    const VkDeviceSize sizes[2] = {VkDeviceSize{16} << 20, VkDeviceSize{32} << 20};
    for (int i = 0; i < 2; ++i) {
        VkBufferCreateInfo bci = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=sizes[i], .usage=usage, .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
        CHECK(vkCreateBuffer(device, &bci, NULL, &buffers[i]));
        VkMemoryRequirements requirements; vkGetBufferMemoryRequirements(device, buffers[i], &requirements);
        uint32_t type = 0;
        while (type < memory.memoryTypeCount && !((requirements.memoryTypeBits & (1u << type)) &&
               (memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))) ++type;
        if (type == memory.memoryTypeCount) { fprintf(stderr, "Vulkan: no device-local memory for an arena\n"); return false; }
        VkMemoryAllocateFlagsInfo flags = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
        VkMemoryAllocateInfo mai = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext=&flags, .allocationSize=requirements.size, .memoryTypeIndex=type};
        CHECK(vkAllocateMemory(device, &mai, NULL, &memories[i]));
        CHECK(vkBindBufferMemory(device, buffers[i], memories[i], 0));
        VkBufferDeviceAddressInfo info = {.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer=buffers[i]};
        addresses[i] = vkGetBufferDeviceAddress(device, &info);
    }
    VkCommandBufferAllocateInfo cai = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool=pool, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount=1};
    VkCommandBuffer command; CHECK(vkAllocateCommandBuffers(device, &cai, &command));
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    const VkDeviceSize mib = VkDeviceSize{1} << 20;
    vkCmdFillBuffer(command, buffers[0], mib, 4096, 0x0a2e0a2e);
    VkMemoryBarrier transfer = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &transfer, 0, NULL, 0, NULL);
    const VkBufferCopy merge = {.srcOffset=mib, .dstOffset=16 * mib + mib, .size=4096};
    vkCmdCopyBuffer(command, buffers[0], buffers[1], 1, &merge);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &transfer, 0, NULL, 0, NULL);
    const VkBufferCopy back = {.srcOffset=16 * mib + mib, .dstOffset=0, .size=4096};
    vkCmdCopyBuffer(command, buffers[1], readback, 1, &back);
    VkMemoryBarrier host = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE)); CHECK(vkQueueWaitIdle(queue));
    uint32_t *words; CHECK(vkMapMemory(device, readback_memory, 0, 4096, 0, (void **)&words));
    bool copied = true; for (int i = 0; i < 1024; ++i) if (words[i] != 0x0a2e0a2e) copied = false;
    vkUnmapMemory(device, readback_memory);
    const bool addressed = addresses[0] && addresses[1];
    printf("Vulkan: arena buffers (16 + 32 MiB, all their memory): device addresses %s, merge copy + readback %s\n",
           addressed ? "PASS" : "FAIL (0)", copied ? "PASS" : "FAIL");
    for (int i = 0; i < 2; ++i) { vkDestroyBuffer(device, buffers[i], NULL); vkFreeMemory(device, memories[i], NULL); }
    return addressed && copied;
}

extern "C" int vulkan_smoke(void) {
    /* Vulkan 1.2 where the loader has it: buffer device addresses (the arena check). */
    uint32_t loader_version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion(&loader_version) != VK_SUCCESS) loader_version = VK_API_VERSION_1_0;
    const uint32_t api = loader_version >= VK_API_VERSION_1_2 ? VK_API_VERSION_1_2 : VK_API_VERSION_1_0;
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName="Uncharted", .apiVersion=api};
    VkInstanceCreateInfo ici = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo=&app};
    std::vector<const char *> instance_names;
    vulkan_portability_instance(ici, instance_names);
    VkInstance instance; CHECK(vkCreateInstance(&ici, NULL, &instance));
    uint32_t count = 0; CHECK(vkEnumeratePhysicalDevices(instance, &count, NULL));
    if (!count) { fprintf(stderr, "Vulkan: no physical devices\n"); vkDestroyInstance(instance, NULL); return 1; }
    VkPhysicalDevice *devices = (VkPhysicalDevice *)calloc(count, sizeof(*devices));
    if (!devices) exit(1);
    CHECK(vkEnumeratePhysicalDevices(instance, &count, devices));
    VkPhysicalDevice physical = devices[0]; free(devices);
    VkPhysicalDeviceProperties properties; vkGetPhysicalDeviceProperties(physical, &properties);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical, &nq, NULL);
    VkQueueFamilyProperties *families = (VkQueueFamilyProperties *)calloc(nq, sizeof(*families));
    if (!families) exit(1);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &nq, families);
    uint32_t family = 0;
    while (family < nq && !(families[family].queueCount && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))) ++family;
    bool sparse_family = false;
    for (uint32_t i = 0; i < nq; ++i) sparse_family |= families[i].queueCount && (families[i].queueFlags & VK_QUEUE_SPARSE_BINDING_BIT);
    free(families);
    VkPhysicalDeviceFeatures base_features; vkGetPhysicalDeviceFeatures(physical, &base_features);
    printf("Vulkan: sparse binding %d, sparse buffers %d, a queue family with sparse binding %d\n",
           int(base_features.sparseBinding), int(base_features.sparseResidencyBuffer), int(sparse_family));
    VkPhysicalDeviceVulkan12Features features12 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    const bool vk12 = api >= VK_API_VERSION_1_2 && properties.apiVersion >= VK_API_VERSION_1_2;
    if (vk12) {
        VkPhysicalDeviceFeatures2 features2 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext=&features12};
        vkGetPhysicalDeviceFeatures2(physical, &features2);
    }
    const bool device_address = vk12 && features12.bufferDeviceAddress;
    VkPhysicalDeviceVulkan12Features enable12 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .bufferDeviceAddress=VK_TRUE};
    if (family == nq) { fprintf(stderr, "Vulkan: no graphics queue\n"); vkDestroyInstance(instance, NULL); return 1; }
    float priority = 1;
    VkDeviceQueueCreateInfo qci = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex=family, .queueCount=1, .pQueuePriorities=&priority};
    VkDeviceCreateInfo dci = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext=device_address ? &enable12 : NULL, .queueCreateInfoCount=1, .pQueueCreateInfos=&qci};
    std::vector<const char *> device_names;
    vulkan_portability_device(physical, dci, device_names);
    VkDevice device; CHECK(vkCreateDevice(physical, &dci, NULL, &device));
    VkQueue queue; vkGetDeviceQueue(device, family, 0, &queue);
    VkBufferCreateInfo bci = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=4096, .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VkBuffer buffer; CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
    VkMemoryRequirements requirements; vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkPhysicalDeviceMemoryProperties memory; vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    uint32_t type = 0, wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (type < memory.memoryTypeCount && !((requirements.memoryTypeBits & (1u << type)) && (memory.memoryTypes[type].propertyFlags & wanted) == wanted)) ++type;
    if (type == memory.memoryTypeCount) { fprintf(stderr, "Vulkan: no coherent host memory\n"); exit(1); }
    VkMemoryAllocateInfo mai = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize=requirements.size, .memoryTypeIndex=type};
    VkDeviceMemory allocation; CHECK(vkAllocateMemory(device, &mai, NULL, &allocation));
    CHECK(vkBindBufferMemory(device, buffer, allocation, 0));
    VkCommandPoolCreateInfo pci = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family};
    VkCommandPool pool; CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool=pool, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount=1};
    VkCommandBuffer command; CHECK(vkAllocateCommandBuffers(device, &cai, &command));
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdFillBuffer(command, buffer, 0, 4096, 0xb100db0e);
    VkMemoryBarrier barrier = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE)); CHECK(vkQueueWaitIdle(queue));
    uint32_t *pixels; CHECK(vkMapMemory(device, allocation, 0, 4096, 0, (void **)&pixels));
    int ok = 1; for (int i=0; i<1024; ++i) if (pixels[i] != 0xb100db0e) ok = 0;
    vkUnmapMemory(device, allocation);
    printf("Vulkan: %s; command submission + 4096-byte readback %s\n", properties.deviceName, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!device_address) printf("Vulkan: no buffer device addresses (Vulkan 1.2): the arena check is left out\n");
    else if (ok) arena_check(physical, device, queue, pool, buffer, allocation);
    vkDestroyCommandPool(device, pool, NULL); vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, allocation, NULL); vkDestroyDevice(device, NULL); vkDestroyInstance(instance, NULL);
    return ok ? 0 : 1;
}
