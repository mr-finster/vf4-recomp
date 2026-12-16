/* A Vulkan overlay that knows one device alone, the last made, as a tester's seems to (HudSight's, under OBS's capture:
 * a crash in its own code as the main window was presented, once Customize had made a device of its own; 16 Dec). An
 * implicit layer for tools/linux/overlay-check.sh: at a present it reads what it kept for that last device's swapchain,
 * which a device that draws to no window never has. Nothing of any real overlay's is here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
struct Last { int *window; };
static struct Last *last;
static PFN_vkGetInstanceProcAddr next_gipa;
static PFN_vkGetDeviceProcAddr next_gdpa;
static PFN_vkCreateSwapchainKHR next_swapchain;
static PFN_vkQueuePresentKHR next_present;
static VKAPI_ATTR VkResult VKAPI_CALL create_instance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *out)
{
	VkLayerInstanceCreateInfo *l = (VkLayerInstanceCreateInfo *)ci->pNext;
	while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO)) l = (VkLayerInstanceCreateInfo *)l->pNext;
	if (!l) return VK_ERROR_INITIALIZATION_FAILED;
	next_gipa = l->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	l->u.pLayerInfo = l->u.pLayerInfo->pNext;
	fprintf(stderr, "overlay: an instance seen\n");
	return ((PFN_vkCreateInstance)next_gipa(NULL, "vkCreateInstance"))(ci, a, out);
}
static VKAPI_ATTR VkResult VKAPI_CALL create_device(VkPhysicalDevice p, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *a, VkDevice *out)
{
	VkLayerDeviceCreateInfo *l = (VkLayerDeviceCreateInfo *)ci->pNext;
	while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO)) l = (VkLayerDeviceCreateInfo *)l->pNext;
	if (!l) return VK_ERROR_INITIALIZATION_FAILED;
	PFN_vkGetInstanceProcAddr gipa = l->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	PFN_vkGetDeviceProcAddr gdpa = l->u.pLayerInfo->pfnNextGetDeviceProcAddr;
	l->u.pLayerInfo = l->u.pLayerInfo->pNext;
	VkResult r = ((PFN_vkCreateDevice)gipa(NULL, "vkCreateDevice"))(p, ci, a, out);
	if (r != VK_SUCCESS) return r;
	next_gdpa = gdpa;
	PFN_vkCreateSwapchainKHR s = (PFN_vkCreateSwapchainKHR)gdpa(*out, "vkCreateSwapchainKHR");
	PFN_vkQueuePresentKHR q = (PFN_vkQueuePresentKHR)gdpa(*out, "vkQueuePresentKHR");
	if (s) next_swapchain = s;
	if (q) next_present = q;
	last = calloc(1, sizeof *last);
	fprintf(stderr, "overlay: a device seen, the one it knows now\n");
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL create_swapchain(VkDevice d, const VkSwapchainCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSwapchainKHR *out)
{
	if (last) { last->window = malloc(sizeof(int)); *last->window = 1; }
	return next_swapchain(d, ci, a, out);
}
static VKAPI_ATTR VkResult VKAPI_CALL present(VkQueue q, const VkPresentInfoKHR *i)
{
	static volatile int seen;
	if (last) seen += *(volatile int *)last->window;   /* (none kept: reading 0x0) */
	return next_present(q, i);
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_device(VkDevice d, const char *n)
{
	if (!strcmp(n, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)get_device;
	if (!strcmp(n, "vkCreateSwapchainKHR")) return (PFN_vkVoidFunction)create_swapchain;
	if (!strcmp(n, "vkQueuePresentKHR")) return (PFN_vkVoidFunction)present;
	return next_gdpa(d, n);
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_instance(VkInstance i, const char *n)
{
	if (!strcmp(n, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)get_instance;
	if (!strcmp(n, "vkCreateInstance")) return (PFN_vkVoidFunction)create_instance;
	if (!strcmp(n, "vkCreateDevice")) return (PFN_vkVoidFunction)create_device;
	if (!strcmp(n, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)get_device;
	if (!strcmp(n, "vkCreateSwapchainKHR")) return (PFN_vkVoidFunction)create_swapchain;
	if (!strcmp(n, "vkQueuePresentKHR")) return (PFN_vkVoidFunction)present;
	return next_gipa ? next_gipa(i, n) : NULL;
}
__attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v)
{
	v->loaderLayerInterfaceVersion = 2;
	v->pfnGetInstanceProcAddr = get_instance;
	v->pfnGetDeviceProcAddr = get_device;
	v->pfnGetPhysicalDeviceProcAddr = NULL;
	return VK_SUCCESS;
}
