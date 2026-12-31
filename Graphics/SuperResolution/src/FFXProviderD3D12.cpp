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

#include <d3d12.h>
#include <atlbase.h>

#include "RenderDeviceD3D12.h"
#include "DeviceContextD3D12.h"
#include "TextureD3D12.h"

// Do not include ffx_api_vk.h in this file: it defines types with the same names differently.
#include <dx12/ffx_api_dx12.h>

namespace Diligent
{

namespace
{

class FFXBackendD3D12 final : public FFXBackend
{
public:
    FFXBackendD3D12(const FFXFunctions& Functions, ID3D12Device* pd3d12Device) :
        FFXBackend{Functions},
        m_pd3d12Device{pd3d12Device}
    {
        m_BackendDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
        m_BackendDesc.device      = pd3d12Device;
    }

    virtual ffxApiHeader* GetBackendDesc() override final
    {
        return &m_BackendDesc.header;
    }

    virtual void* GetVersionQueryDevice() override final
    {
        return m_pd3d12Device;
    }

    virtual FfxApiResource GetResource(ITextureView* pView, FfxApiResourceState State) const override final
    {
        return pView != nullptr ?
            ffxApiGetResourceDX12(ClassPtrCast<ITextureD3D12>(pView->GetTexture())->GetD3D12Texture(), State) :
            FfxApiResource{};
    }

    virtual void* GetCommandList(IDeviceContext* pContext) const override final
    {
        return ClassPtrCast<IDeviceContextD3D12>(pContext)->GetD3D12CommandList();
    }

private:
    CComPtr<ID3D12Device>    m_pd3d12Device;
    ffxCreateBackendDX12Desc m_BackendDesc{};
};

} // namespace

std::unique_ptr<SuperResolutionProvider> CreateFFXProviderD3D12(IRenderDevice* pDevice)
{
    if (pDevice->GetDeviceInfo().Type != RENDER_DEVICE_TYPE_D3D12 || pDevice->GetAdapterInfo().Type == ADAPTER_TYPE_SOFTWARE)
        return nullptr;

    const FFXFunctions Functions = LoadFFXFunctions("amd_fidelityfx_loader_dx12.dll");
    if (!Functions)
        return nullptr;

    ID3D12Device* pd3d12Device = ClassPtrCast<IRenderDeviceD3D12>(pDevice)->GetD3D12Device();
    return std::make_unique<FFXProvider>(pDevice, std::make_shared<FFXBackendD3D12>(Functions, pd3d12Device));
}

} // namespace Diligent
