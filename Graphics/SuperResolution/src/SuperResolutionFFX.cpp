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
#include "SuperResolutionVariants.hpp"
#include "BasicMath.hpp"
#include "DebugUtilities.hpp"
#include "EngineMemory.h"
#include "StringTools.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <string>

#include "WinHPreface.h"
#include <Windows.h>
#include "WinHPostface.h"

namespace Diligent
{

namespace
{

// The lowest 31 bits of an FFX version id are the version, and bit 31 marks a version provided by the driver.
constexpr uint64_t FFXVersionMask       = 0x7FFFFFFFu;
constexpr uint64_t FFXDriverVersionFlag = 0x80000000u;

constexpr float MillisecondsPerSecond = 1000.f;

constexpr float MaxUpscaleRatio = 3.f;

HMODULE LoadFFXLoader(const char* LoaderDLLName)
{
    // Prefer the directory of the module that contains this code: the SuperResolution DLL may be in a subfolder.
    // The FFX loader then finds the upscaler DLL next to itself.
    HMODULE hThisModule = NULL;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&LoadFFXLoader), &hThisModule))
    {
        std::wstring Path(MAX_PATH, L'\0');
        DWORD        Length = 0;
        while ((Length = GetModuleFileNameW(hThisModule, &Path[0], static_cast<DWORD>(Path.size()))) == Path.size())
            Path.resize(Path.size() * 2);
        Path.resize(Length);

        const size_t SlashPos = Path.find_last_of(L"\\/");
        if (SlashPos != std::wstring::npos)
        {
            Path.resize(SlashPos + 1);
            Path.append(LoaderDLLName, LoaderDLLName + strlen(LoaderDLLName));
            if (HMODULE hLoader = LoadLibraryExW(Path.c_str(), NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
                return hLoader;
        }
    }

    return LoadLibraryExA(LoaderDLLName, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}

#ifdef DILIGENT_DEBUG
void FFXMessageCallback(uint32_t Type, const wchar_t* Message)
{
    const std::string Text = Message != nullptr ? NarrowString(Message) : "";

    if (Type == FFX_API_MESSAGE_TYPE_ERROR)
        LOG_ERROR_MESSAGE("FFX: ", Text);
    else
        LOG_WARNING_MESSAGE("FFX: ", Text);
}
#endif

// Returns the per-dimension upscale ratio of the FSR quality mode, or 0 if there is no such mode.
// The ratios are the same for all FSR versions. They are not queried from the SDK, because every query
// without a context checks the driver-provided FSR version, which takes tens of milliseconds.
float GetUpscaleRatio(SUPER_RESOLUTION_OPTIMIZATION_TYPE Type)
{
    static_assert(SUPER_RESOLUTION_OPTIMIZATION_TYPE_COUNT == 6, "Please update the switch below to handle the new optimization type");
    switch (Type)
    {
            // clang-format off
        case SUPER_RESOLUTION_OPTIMIZATION_TYPE_MAX_QUALITY:      return 0.f; // FSR has no mode between NativeAA and Quality
        case SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_QUALITY:     return 1.5f;            // Quality
        case SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED:         return 1.7f;            // Balanced
        case SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_PERFORMANCE: return 2.f;             // Performance
        case SUPER_RESOLUTION_OPTIMIZATION_TYPE_MAX_PERFORMANCE:  return MaxUpscaleRatio; // Ultra Performance
        case SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE:           return 1.f;             // NativeAA
        default:                                                  return 0.f;
            // clang-format on
    }
}

Uint32 GetRenderSize(Uint32 OutputSize, float UpscaleRatio)
{
    return std::max(static_cast<Uint32>(static_cast<float>(OutputSize) / UpscaleRatio), 1u);
}

// The jitter sequence length that FSR expects for the upscale ratio.
Uint32 GetJitterPhaseCount(Uint32 InputWidth, Uint32 OutputWidth)
{
    constexpr float BasePhaseCount = 8.f;

    const float UpscaleRatio = static_cast<float>(OutputWidth) / static_cast<float>(InputWidth);
    return std::max(static_cast<Uint32>(BasePhaseCount * UpscaleRatio * UpscaleRatio), 1u);
}

bool IsInfiniteFarPlane(float Distance)
{
    return !(Distance < FLT_MAX);
}

uint32_t ComputeFFXContextFlags(SUPER_RESOLUTION_FLAGS Flags, const ExecuteSuperResolutionAttribs& Attribs)
{
    uint32_t FFXFlags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE;

    if (Flags & SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE)
        FFXFlags |= FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    if (Attribs.CameraNear > Attribs.CameraFar)
        FFXFlags |= FFX_UPSCALE_ENABLE_DEPTH_INVERTED;
    if (IsInfiniteFarPlane(std::max(Attribs.CameraNear, Attribs.CameraFar)))
        FFXFlags |= FFX_UPSCALE_ENABLE_DEPTH_INFINITE;
#ifdef DILIGENT_DEBUG
    FFXFlags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
#endif

    return FFXFlags;
}

// FFX creates its own views of the first mip level and array slice of a texture.
bool IsFirstSubresourceView(const ITextureView* pView)
{
    return pView == nullptr || (pView->GetDesc().MostDetailedMip == 0 && pView->GetDesc().FirstArraySlice == 0);
}

class SuperResolutionFFX final : public SuperResolutionBase
{
public:
    SuperResolutionFFX(IReferenceCounters*         pRefCounters,
                       const SuperResolutionDesc&  Desc,
                       const SuperResolutionInfo&  Info,
                       IRenderDevice*              pDevice,
                       std::shared_ptr<FFXBackend> pBackend) :
        SuperResolutionBase{pRefCounters, Desc, Info},
        m_pDevice{pDevice},
        m_pBackend{std::move(pBackend)}
    {
        // FSR uses the same centered Halton(2,3) sequence.
        PopulateHaltonJitterPattern(m_JitterPattern, GetJitterPhaseCount(m_Desc.InputWidth, m_Desc.OutputWidth));
    }

    ~SuperResolutionFFX()
    {
        std::lock_guard<std::mutex> Lock{FFXBackend::GetMutex()};
        ReleaseContext();
    }

    virtual Bool DILIGENT_CALL_TYPE Execute(const ExecuteSuperResolutionAttribs& Attribs) override final
    {
        ValidateExecuteSuperResolutionAttribs(m_Desc, m_Info, Attribs);
        DEV_CHECK_SUPER_RESOLUTION(m_Desc.Name, Attribs.PreExposure > 0, "PreExposure must be greater than zero");
        DEV_CHECK_SUPER_RESOLUTION(m_Desc.Name, Attribs.TimeDeltaInSeconds >= 0, "TimeDeltaInSeconds must be non-negative");

        if (Attribs.pContext->GetDesc().IsDeferred)
        {
            LOG_ERROR_MESSAGE("FSR upscaling requires an immediate context, as it flushes the context");
            return False;
        }
        for (const ITextureView* pView : {Attribs.pColorTextureSRV, Attribs.pDepthTextureSRV, Attribs.pMotionVectorsSRV,
                                          Attribs.pExposureTextureSRV, Attribs.pReactiveMaskTextureSRV, Attribs.pOutputTextureView})
        {
            if (!IsFirstSubresourceView(pView))
            {
                LOG_ERROR_MESSAGE("FSR upscaling only supports views of the first mip level and array slice");
                return False;
            }
        }

        std::lock_guard<std::mutex> Lock{FFXBackend::GetMutex()};
        if (!AcquireContext(Attribs))
            return False;

        TransitionResourceStates(Attribs);

        ITextureView* const pDepthSRV = GetTypedDepthSRV(m_pDevice, Attribs);
        if (pDepthSRV == nullptr)
            return False;

        const bool AutoExposure = (m_Desc.Flags & SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE) != 0;
        // Reverse Z is reported by the context flags. The planes are always passed in increasing order.
        const float NearPlane = std::min(Attribs.CameraNear, Attribs.CameraFar);
        const float FarPlane  = std::max(Attribs.CameraNear, Attribs.CameraFar);

        ffxDispatchDescUpscale Dispatch{};
        Dispatch.header.type             = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        Dispatch.color                   = m_pBackend->GetResource(Attribs.pColorTextureSRV, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        Dispatch.depth                   = m_pBackend->GetResource(pDepthSRV, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        Dispatch.motionVectors           = m_pBackend->GetResource(Attribs.pMotionVectorsSRV, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        Dispatch.exposure                = m_pBackend->GetResource(AutoExposure ? nullptr : Attribs.pExposureTextureSRV, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        Dispatch.reactive                = m_pBackend->GetResource(Attribs.pReactiveMaskTextureSRV, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        Dispatch.output                  = m_pBackend->GetResource(Attribs.pOutputTextureView, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch.jitterOffset            = {Attribs.JitterX, Attribs.JitterY};
        Dispatch.motionVectorScale       = {Attribs.MotionVectorScaleX, Attribs.MotionVectorScaleY};
        Dispatch.renderSize              = {m_Desc.InputWidth, m_Desc.InputHeight};
        Dispatch.upscaleSize             = {m_Desc.OutputWidth, m_Desc.OutputHeight};
        Dispatch.enableSharpening        = (m_Desc.Flags & SUPER_RESOLUTION_FLAG_ENABLE_SHARPENING) != 0;
        Dispatch.sharpness               = clamp(Attribs.Sharpness, 0.f, 1.f);
        Dispatch.frameTimeDelta          = Attribs.TimeDeltaInSeconds * MillisecondsPerSecond;
        Dispatch.preExposure             = Attribs.PreExposure;
        Dispatch.reset                   = Attribs.ResetHistory != False;
        Dispatch.cameraNear              = NearPlane;
        Dispatch.cameraFar               = IsInfiniteFarPlane(FarPlane) ? FLT_MAX : FarPlane;
        Dispatch.cameraFovAngleVertical  = Attribs.CameraFovAngleVert;
        Dispatch.viewSpaceToMetersFactor = 1.f;
        Dispatch.commandList             = m_pBackend->GetCommandList(Attribs.pContext);

        const ffxReturnCode_t Result = m_pBackend->GetFunctions().Dispatch(&m_FFXContext, &Dispatch.header);
        if (Result != FFX_API_RETURN_OK)
            LOG_ERROR_MESSAGE("FSR upscaling dispatch failed. FFX result: ", Result);

        // FFX changes the state of the native command list (descriptor heaps, pipelines, etc.) that
        // the device context caches. Flushing the context makes it start with a clean state.
        // It also means that no context holds unsubmitted FFX commands when the FFX context is released.
        Attribs.pContext->Flush();

        return Result == FFX_API_RETURN_OK ? True : False;
    }

private:
    // The depth configuration is only known at execution time, so the FFX context is created by the first
    // execution, and is recreated if the configuration changes.
    bool AcquireContext(const ExecuteSuperResolutionAttribs& Attribs)
    {
        const uint32_t Flags = ComputeFFXContextFlags(m_Desc.Flags, Attribs);
        if (m_FFXContext != nullptr && m_FFXContextFlags == Flags)
            return true;

        ReleaseContext();

        m_VersionDesc         = {};
        m_VersionDesc.header  = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION, m_pBackend->GetBackendDesc()};
        m_VersionDesc.version = FFX_UPSCALER_VERSION;

        // Do not override the version: that would disable newer versions provided by the driver.
        m_UpscaleDesc                = {};
        m_UpscaleDesc.header         = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &m_VersionDesc.header};
        m_UpscaleDesc.flags          = Flags;
        m_UpscaleDesc.maxRenderSize  = {m_Desc.InputWidth, m_Desc.InputHeight};
        m_UpscaleDesc.maxUpscaleSize = {m_Desc.OutputWidth, m_Desc.OutputHeight};
#ifdef DILIGENT_DEBUG
        m_UpscaleDesc.fpMessage = FFXMessageCallback;
#endif

        const FFXFunctions&   FFX    = m_pBackend->GetFunctions();
        const ffxReturnCode_t Result = FFX.CreateContext(&m_FFXContext, &m_UpscaleDesc.header, nullptr);
        if (Result != FFX_API_RETURN_OK)
        {
            LOG_ERROR_MESSAGE("Failed to create FSR upscaling context. FFX result: ", Result);
            m_FFXContext = nullptr;
            return false;
        }
        m_FFXContextFlags = Flags;

        ffxQueryGetProviderVersion VersionQuery{};
        VersionQuery.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if (FFX.Query(&m_FFXContext, &VersionQuery.header) == FFX_API_RETURN_OK && VersionQuery.versionName != nullptr)
            LOG_INFO_MESSAGE("Created FSR upscaling context, version ", VersionQuery.versionName);

        return true;
    }

    void ReleaseContext()
    {
        if (m_FFXContext == nullptr)
            return;

        m_pDevice->IdleGPU();
        m_pBackend->GetFunctions().DestroyContext(&m_FFXContext, nullptr);
        m_FFXContext = nullptr;
    }

private:
    RefCntAutoPtr<IRenderDevice>      m_pDevice;
    const std::shared_ptr<FFXBackend> m_pBackend;

    // FFX requires the creation descriptors to stay alive until the context is destroyed.
    ffxCreateContextDescUpscaleVersion m_VersionDesc{};
    ffxCreateContextDescUpscale        m_UpscaleDesc{};

    ffxContext m_FFXContext      = nullptr;
    uint32_t   m_FFXContextFlags = 0;
};

} // namespace

FFXFunctions LoadFFXFunctions(const char* LoaderDLLName)
{
    FFXFunctions Functions;

    HMODULE hLoader = LoadFFXLoader(LoaderDLLName);
    if (hLoader == NULL)
    {
        LOG_INFO_MESSAGE(LoaderDLLName, " is not found. AMD FSR temporal upscaling will be disabled.");
        return Functions;
    }

    Functions.CreateContext  = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(hLoader, "ffxCreateContext"));
    Functions.DestroyContext = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(hLoader, "ffxDestroyContext"));
    Functions.Query          = reinterpret_cast<PfnFfxQuery>(GetProcAddress(hLoader, "ffxQuery"));
    Functions.Dispatch       = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(hLoader, "ffxDispatch"));
    if (!Functions)
        LOG_WARNING_MESSAGE(LoaderDLLName, " does not export the FFX API. AMD FSR temporal upscaling will be disabled.");

    return Functions;
}

std::mutex& FFXBackend::GetMutex()
{
    static std::mutex Mutex;
    return Mutex;
}

FFXProvider::FFXProvider(IRenderDevice* pDevice, std::shared_ptr<FFXBackend> pBackend) :
    m_pDevice{pDevice},
    m_pBackend{std::move(pBackend)}
{
}

void FFXProvider::EnumerateVariants(std::vector<SuperResolutionInfo>& Variants)
{
    const FFXFunctions& FFX = m_pBackend->GetFunctions();

    std::lock_guard<std::mutex> Lock{FFXBackend::GetMutex()};

    uint64_t                VersionCount = 0;
    ffxQueryDescGetVersions VersionsQuery{};
    VersionsQuery.header.type    = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    VersionsQuery.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    VersionsQuery.device         = m_pBackend->GetVersionQueryDevice();
    VersionsQuery.outputCount    = &VersionCount;
    if (FFX.Query(nullptr, &VersionsQuery.header) != FFX_API_RETURN_OK || VersionCount == 0)
    {
        LOG_INFO_MESSAGE("AMD FSR temporal upscaling is not available on this device.");
        return;
    }

    std::vector<uint64_t>    VersionIds(static_cast<size_t>(VersionCount));
    std::vector<const char*> VersionNames(static_cast<size_t>(VersionCount));
    VersionsQuery.versionIds   = VersionIds.data();
    VersionsQuery.versionNames = VersionNames.data();
    if (FFX.Query(nullptr, &VersionsQuery.header) != FFX_API_RETURN_OK || VersionCount == 0)
    {
        LOG_WARNING_MESSAGE("Failed to query FSR upscaling versions.");
        return;
    }

    // Report the version that the SDK selects by default: the newest one, and
    // the application's own one if the driver provides the same version.
    const size_t NumVersions = std::min(static_cast<size_t>(VersionCount), VersionIds.size());
    size_t       SelectedIdx = 0;
    for (size_t Idx = 1; Idx < NumVersions; ++Idx)
    {
        const uint64_t Version         = VersionIds[Idx] & FFXVersionMask;
        const uint64_t SelectedVersion = VersionIds[SelectedIdx] & FFXVersionMask;
        const bool     FromDriver      = (VersionIds[Idx] & FFXDriverVersionFlag) != 0;
        if (Version > SelectedVersion || (Version == SelectedVersion && !FromDriver))
            SelectedIdx = Idx;
    }

    SuperResolutionInfo Info{};
    Info.Provider         = SUPER_RESOLUTION_PROVIDER_FSR;
    Info.VariantId        = VariantId_FSRTemporal;
    Info.Type             = SUPER_RESOLUTION_TYPE_TEMPORAL;
    Info.TemporalCapFlags = SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE |
        SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_SHARPNESS |
        SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE_RESOLUTION;

    // Copy the name now: the SDK may overwrite it in later queries.
    const char* VersionName = VersionNames[SelectedIdx] != nullptr ? VersionNames[SelectedIdx] : "";
    snprintf(Info.Name, sizeof(Info.Name), "FFX: %s%s", strstr(VersionName, "FSR") != nullptr ? "" : "FSR ", VersionName);

    // The optional inputs depend on the FSR version.
    ffxQueryDescUpscaleGetResourceRequirements RequirementsQuery{};
    RequirementsQuery.header = {FFX_API_QUERY_DESC_TYPE_UPSCALE_GET_RESOURCE_REQUIREMENTS, m_pBackend->GetBackendDesc()};
    if (FFX.Query(nullptr, &RequirementsQuery.header) == FFX_API_RETURN_OK)
    {
        const uint64_t Resources = RequirementsQuery.required_resources | RequirementsQuery.optional_resources;
        if (Resources & FFX_API_QUERY_RESOURCE_INPUT_EXPOSURE)
            Info.TemporalCapFlags |= SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_EXPOSURE_SCALE_TEXTURE;
        if (Resources & FFX_API_QUERY_RESOURCE_INPUT_REACTIVEMASK)
            Info.TemporalCapFlags |= SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_REACTIVE_MASK;
    }
    else
    {
        LOG_WARNING_MESSAGE("Failed to query FSR upscaling resource requirements.");
    }

    Variants.push_back(Info);
    LOG_INFO_MESSAGE("AMD FSR temporal upscaling is available: ", Info.Name);
}

SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS FFXProvider::GetSourceSettings(const SuperResolutionSourceSettingsAttribs& Attribs,
                                                                       SuperResolutionSourceSettings&              Settings)
{
    Settings = {};

    if (!CheckSourceSettingsAttribs(Attribs))
        return SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_ERROR;

    const float UpscaleRatio = GetUpscaleRatio(Attribs.OptimizationType);
    if (UpscaleRatio == 0)
        return SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_UNSUPPORTED;

    Settings.OptimalInputWidth  = GetRenderSize(Attribs.OutputWidth, UpscaleRatio);
    Settings.OptimalInputHeight = GetRenderSize(Attribs.OutputHeight, UpscaleRatio);
    // NATIVE accepts only the output resolution. The other types accept any input up to the largest upscale ratio.
    const float MinSizeRatio = Attribs.OptimizationType == SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE ? UpscaleRatio : MaxUpscaleRatio;
    Settings.MinInputWidth   = GetRenderSize(Attribs.OutputWidth, MinSizeRatio);
    Settings.MinInputHeight  = GetRenderSize(Attribs.OutputHeight, MinSizeRatio);
    Settings.MaxInputWidth   = Attribs.OutputWidth;
    Settings.MaxInputHeight  = Attribs.OutputHeight;
    return SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_SUCCESS;
}

void FFXProvider::CreateSuperResolution(const SuperResolutionDesc& Desc, const SuperResolutionInfo& Info, ISuperResolution** ppUpscaler)
{
    DEV_CHECK_ERR(ppUpscaler != nullptr, "ppUpscaler must not be null");

    SuperResolutionFFX* pUpscaler = NEW_RC_OBJ(GetRawAllocator(), "SuperResolutionFFX instance", SuperResolutionFFX)(Desc, Info, m_pDevice, m_pBackend);
    pUpscaler->QueryInterface(IID_SuperResolution, reinterpret_cast<IObject**>(ppUpscaler));
}

} // namespace Diligent
