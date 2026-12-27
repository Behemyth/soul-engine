module;

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#endif

export module synodic.soul.raster.backend.vulkan:native_window;

import std;

export namespace synodic::soul::vulkan
{
	[[nodiscard]] inline std::uint64_t CreateNativeWindowSurface(
		std::uint64_t instanceHandle, std::uintptr_t windowHandle)
	{
#ifdef _WIN32
		auto instance = reinterpret_cast<VkInstance>(instanceHandle);
		auto window = reinterpret_cast<HWND>(windowHandle);
		if (!instance || !window || !IsWindow(window))
			throw std::invalid_argument("Invalid Vulkan instance or native window");
		auto createSurface = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(
			vkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
		if (!createSurface)
			throw std::runtime_error("Vulkan Win32 surface extension is unavailable");
		VkWin32SurfaceCreateInfoKHR info{};
		info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
		info.hinstance = GetModuleHandleW(nullptr);
		info.hwnd = window;
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		if (createSurface(instance, &info, nullptr, &surface) != VK_SUCCESS)
			throw std::runtime_error("Failed to create Vulkan native window surface");
		return reinterpret_cast<std::uint64_t>(surface);
#else
		static_cast<void>(instanceHandle);
		static_cast<void>(windowHandle);
		throw std::runtime_error("Native window Vulkan surfaces are not supported on this platform");
#endif
	}
}
