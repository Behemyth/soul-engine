#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#define SOUL_EDITOR_BRIDGE_CAPSULE "soul_engine.editor_bridge.v3"
#define SOUL_EDITOR_BRIDGE_VERSION 3u

struct SoulEditorVulkanDevice {
	VkInstance instance;
	VkPhysicalDevice physical_device;
	VkDevice device;
	VkQueue queue;
	uint32_t queue_family;
};

struct SoulEditorBridge {
	uint32_t version;
	void* context;
	int (*open)(void*, const char*, uint64_t*, struct SoulEditorVulkanDevice*, char*, size_t);
	int (*attach)(void*, uint64_t, VkImage, VkImageView, uint32_t, uint32_t, char*, size_t);
	int (*record)(void*, uint64_t, VkCommandBuffer, char*, size_t);
	int (*set_orbit)(void*, uint64_t, float, float, char*, size_t);
	int (*detach)(void*, uint64_t, char*, size_t);
	int (*close)(void*, uint64_t, char*, size_t);
};
