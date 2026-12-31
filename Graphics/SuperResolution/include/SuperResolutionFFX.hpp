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

#pragma once

#include <memory>
#include <mutex>
#include <vector>

#include "SuperResolutionProvider.hpp"
#include "SuperResolutionBase.hpp"
#include "RenderDevice.h"
#include "RefCntAutoPtr.hpp"

#include <ffx_api.h>
#include <ffx_api_types.h>
#include <ffx_upscale.h>

namespace Diligent
{

/// Entry points of an FFX API loader DLL (amd_fidelityfx_loader_*.dll).
struct FFXFunctions
{
    PfnFfxCreateContext  CreateContext  = nullptr;
    PfnFfxDestroyContext DestroyContext = nullptr;
    PfnFfxQuery          Query          = nullptr;
    PfnFfxDispatch       Dispatch       = nullptr;

    explicit operator bool() const
    {
        return CreateContext != nullptr && DestroyContext != nullptr && Query != nullptr && Dispatch != nullptr;
    }
};

/// Loads the FFX API loader DLL that is deployed next to this module or next to the executable.
/// The DLL stays loaded until the process exits. Returns empty functions if it is not available.
FFXFunctions LoadFFXFunctions(const char* LoaderDLLName);

/// Device-specific part of the FFX API descriptors.
class FFXBackend
{
public:
    virtual ~FFXBackend() = default;

    /// Returns the backend descriptor that is chained to context creation and context-less queries.
    /// The descriptor is owned by the backend, and its pNext is null.
    virtual ffxApiHeader* GetBackendDesc() = 0;

    /// Returns the device pointer for ffxQueryDescGetVersions.
    virtual void* GetVersionQueryDevice() = 0;

    /// Returns the resource for the texture view, or an empty resource if the view is null.
    virtual FfxApiResource GetResource(ITextureView* pView, FfxApiResourceState State) const = 0;

    /// Returns the native command list of the context with all pending barriers recorded.
    virtual void* GetCommandList(IDeviceContext* pContext) const = 0;

    const FFXFunctions& GetFunctions() const { return m_Functions; }

    /// FFX API calls are not documented as thread-safe, so they are serialized with this mutex.
    static std::mutex& GetMutex();

protected:
    explicit FFXBackend(const FFXFunctions& Functions) :
        m_Functions{Functions}
    {}

private:
    const FFXFunctions m_Functions;
};

/// Temporal upscaler provider that uses the AMD FSR SDK.
///
/// The SDK selects the newest FSR version that the device supports, e.g. FSR 4 or FSR 3.1,
/// so the variant name reports the version rather than assuming FSR 4.
class FFXProvider final : public SuperResolutionProvider
{
public:
    FFXProvider(IRenderDevice* pDevice, std::shared_ptr<FFXBackend> pBackend);

    virtual void EnumerateVariants(std::vector<SuperResolutionInfo>& Variants) override final;

    virtual SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS GetSourceSettings(const SuperResolutionSourceSettingsAttribs& Attribs,
                                                                      SuperResolutionSourceSettings&              Settings) override final;

    virtual void CreateSuperResolution(const SuperResolutionDesc& Desc,
                                       const SuperResolutionInfo& Info,
                                       ISuperResolution**         ppUpscaler) override final;

private:
    RefCntAutoPtr<IRenderDevice>      m_pDevice;
    const std::shared_ptr<FFXBackend> m_pBackend;
};

} // namespace Diligent
