/*
 *  Copyright 2026 Diligent Graphics LLC
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 *  In no event and under no legal theory, whether in tort (including negligence),
 *  contract, or otherwise, unless required by applicable law (such as deliberate
 *  and grossly negligent acts) or agreed to in writing, shall any Contributor be
 *  liable for any damages, including any direct, indirect, special, incidental,
 *  or consequential damages of any character arising as a result of this License or
 *  out of the use or inability to use the software (including but not limited to damages
 *  for loss of goodwill, work stoppage, computer failure or malfunction, or any and
 *  all other commercial damages or losses), even if such Contributor has been advised
 *  of the possibility of such damages.
 */

#include "SuperResolutionFFX.hpp"

#include "WinHPreface.h"
#include <Windows.h>
#include "WinHPostface.h"

#include "../include/VulkanUtilities/VulkanHeaders.h"
#include "../include/VulkanTypeConversions.hpp"

#include "RenderDeviceVk.h"
#include "DeviceContextVk.h"
#include "TextureVk.h"
#include "GraphicsAccessories.hpp"

// Do not include ffx_api_dx12.h in this file: it defines types with the same names differently.
#include <vk/ffx_api_vk.h>

namespace Diligent
{

namespace
{

class FFXBackendVk final : public FFXBackend
{
public:
    FFXBackendVk(const FFXFunctions& Functions, IRenderDeviceVk* pDevice, PFN_vkGetDeviceProcAddr GetDeviceProcAddr) :
        FFXBackend{Functions}
    {
        m_DeviceContext.vkDevice         = pDevice->GetVkDevice();
        m_DeviceContext.vkPhysicalDevice = pDevice->GetVkPhysicalDevice();
        m_DeviceContext.vkDeviceProcAddr = GetDeviceProcAddr;

        m_BackendDesc.header.type   = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        m_BackendDesc.deviceContext = m_DeviceContext;
    }

    virtual ffxApiHeader* GetBackendDesc() override final
    {
        return &m_BackendDesc.header;
    }

    virtual void* GetVersionQueryDevice() override final
    {
        return &m_DeviceContext;
    }

    virtual FfxApiResource GetResource(ITextureView* pView, FfxApiResourceState State) const override final
    {
        if (pView == nullptr)
            return {};

        ITextureVk*        pTextureVk = ClassPtrCast<ITextureVk>(pView->GetTexture());
        const TextureDesc& TexDesc    = pTextureVk->GetDesc();

        // FFX creates its own view and selects the aspect by the image format, so a depth image must be described
        // with its depth format, which the engine also uses to create a typeless depth image. Other images may be
        // typeless too, and are described with the format of the view.
        const TEXTURE_FORMAT DepthFormat   = (TexDesc.BindFlags & BIND_DEPTH_STENCIL) != 0 ? GetDefaultTextureViewFormat(TexDesc, TEXTURE_VIEW_DEPTH_STENCIL) : TexDesc.Format;
        const COMPONENT_TYPE ComponentType = GetTextureFormatAttribs(DepthFormat).ComponentType;
        const bool           IsDepth       = ComponentType == COMPONENT_TYPE_DEPTH || ComponentType == COMPONENT_TYPE_DEPTH_STENCIL;

        // Do not set VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT: FFX takes it for an sRGB image.
        VkImageCreateInfo ImageCI{};
        ImageCI.sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ImageCI.imageType   = VK_IMAGE_TYPE_2D;
        ImageCI.format      = TexFormatToVkFormat(IsDepth ? DepthFormat : pView->GetDesc().Format);
        ImageCI.extent      = {TexDesc.Width, TexDesc.Height, 1};
        ImageCI.mipLevels   = TexDesc.MipLevels;
        ImageCI.arrayLayers = TexDesc.GetArraySize();
        ImageCI.usage       = (TexDesc.BindFlags & BIND_UNORDERED_ACCESS) != 0 ? VK_IMAGE_USAGE_STORAGE_BIT : 0;

        const VkImage vkImage = pTextureVk->GetVkImage();
        return ffxApiGetResourceVK(vkImage, ffxApiGetImageResourceDescriptionVK(vkImage, ImageCI, FFX_API_RESOURCE_USAGE_READ_ONLY), State);
    }

    virtual void* GetCommandList(IDeviceContext* pContext) const override final
    {
        return ClassPtrCast<IDeviceContextVk>(pContext)->GetVkCommandBuffer();
    }

private:
    VkDeviceContext        m_DeviceContext{};
    ffxCreateBackendVKDesc m_BackendDesc{};
};

} // namespace

std::unique_ptr<SuperResolutionProvider> CreateFFXProviderVk(IRenderDevice* pDevice)
{
    if (pDevice->GetDeviceInfo().Type != RENDER_DEVICE_TYPE_VULKAN || pDevice->GetAdapterInfo().Type == ADAPTER_TYPE_SOFTWARE)
        return nullptr;

    // FFX uses 16-bit floats if the physical device supports them, and can't tell if the feature is enabled.
    if (pDevice->GetAdapterInfo().Features.ShaderFloat16 != DEVICE_FEATURE_STATE_DISABLED &&
        pDevice->GetDeviceInfo().Features.ShaderFloat16 != DEVICE_FEATURE_STATE_ENABLED)
    {
        LOG_INFO_MESSAGE("The ShaderFloat16 device feature is not enabled. AMD FSR temporal upscaling will be disabled.");
        return nullptr;
    }

    const FFXFunctions Functions = LoadFFXFunctions("amd_fidelityfx_loader_vk.dll");
    if (!Functions)
        return nullptr;

    // The Vulkan functions loaded by the engine are not accessible from this module, but
    // the loader DLL is already loaded, as there is a Vulkan device.
    HMODULE                 hVulkan           = GetModuleHandleA("vulkan-1.dll");
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr = hVulkan != NULL ?
        reinterpret_cast<PFN_vkGetDeviceProcAddr>(GetProcAddress(hVulkan, "vkGetDeviceProcAddr")) :
        nullptr;
    if (GetDeviceProcAddr == nullptr)
    {
        LOG_WARNING_MESSAGE("vkGetDeviceProcAddr is not found. AMD FSR temporal upscaling will be disabled.");
        return nullptr;
    }

    return std::make_unique<FFXProvider>(pDevice, std::make_shared<FFXBackendVk>(Functions, ClassPtrCast<IRenderDeviceVk>(pDevice), GetDeviceProcAddr));
}

} // namespace Diligent
