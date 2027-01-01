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

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "GPUTestingEnvironment.hpp"
#include "GraphicsAccessories.hpp"
#include "SuperResolutionFactory.h"
#include "SuperResolutionFactoryLoader.h"
#include "../../../Graphics/SuperResolution/include/SuperResolutionVariants.hpp"

#if ARCHIVER_SUPPORTED
#    include "SerializationDevice.h"
#    include "GraphicsTypesX.hpp"
#    include "CommonlyUsedStates.h"
#endif

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

extern "C"
{
    int TestSuperResolutionCInterface(void* pUpscaler);
    int TestSuperResolutionFactoryCInterface(void* pFactory);
}

namespace
{

static RefCntAutoPtr<ISuperResolutionFactory> GetFactory()
{
    SuperResolutionFactoryCreateInfo CreateInfo;
    CreateInfo.pDevice = GPUTestingEnvironment::GetInstance()->GetDevice();
    RefCntAutoPtr<ISuperResolutionFactory> pFactory;
    LoadAndCreateSuperResolutionFactory(CreateInfo, &pFactory);
    return pFactory;
}

static const SuperResolutionInfo* FindVariantByType(const SuperResolutionInfo* pVariants, Uint32 NumVariants, SUPER_RESOLUTION_TYPE Type)
{
    for (Uint32 VariantIdx = 0; VariantIdx < NumVariants; ++VariantIdx)
    {
        if (pVariants[VariantIdx].Type == Type)
            return &pVariants[VariantIdx];
    }
    return nullptr;
}

TEST(SuperResolutionTest, EnumerateVariants)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    if (NumVariants == 0)
    {
        GTEST_SKIP() << "No super resolution variants available on this device";
    }

    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    for (Uint32 VariantIdx = 0; VariantIdx < NumVariants; ++VariantIdx)
    {
        EXPECT_NE(Variants[VariantIdx].Name[0], '\0') << "Variant " << VariantIdx << " has empty name";
        EXPECT_NE(Variants[VariantIdx].VariantId, IID_Unknown) << "Variant " << VariantIdx << " has unknown UID";
        const auto& Info             = Variants[VariantIdx];
        const auto  ExpectedProvider = Info.VariantId == VariantId_DLSS                               ? SUPER_RESOLUTION_PROVIDER_DLSS :
            Info.VariantId == VariantId_FSRSpatial || Info.VariantId == VariantId_FSRTemporal         ? SUPER_RESOLUTION_PROVIDER_FSR :
            Info.VariantId == VariantId_MetalFXSpatial || Info.VariantId == VariantId_MetalFXTemporal ? SUPER_RESOLUTION_PROVIDER_METALFX :
                                                                                                        SUPER_RESOLUTION_PROVIDER_DIRECTSR;
        EXPECT_EQ(ExpectedProvider, Info.Provider) << Info.Name;
    }

    // Keep guard elements allocated so capacity regressions are detected without
    // allowing the test itself to write outside the allocation.
    SuperResolutionInfo Guard;
    Guard.VariantId = IID_Unknown;
    snprintf(Guard.Name, sizeof(Guard.Name), "Enumeration guard");
    for (Uint32 Capacity = 0; Capacity <= NumVariants + 1; ++Capacity)
    {
        std::vector<SuperResolutionInfo> LimitedVariants(NumVariants + 2, Guard);
        Uint32                           NumWritten = Capacity;
        pFactory->EnumerateVariants(NumWritten, LimitedVariants.data());
        EXPECT_EQ(NumWritten, std::min(Capacity, NumVariants));

        for (Uint32 Idx = 0; Idx < std::min(Capacity, NumVariants); ++Idx)
            EXPECT_EQ(LimitedVariants[Idx], Variants[Idx]);
        for (Uint32 Idx = std::min(Capacity, NumVariants); Idx < LimitedVariants.size(); ++Idx)
            EXPECT_EQ(LimitedVariants[Idx], Guard);
    }
}

TEST(SuperResolutionTest, ProviderIdentity)
{
    SuperResolutionInfo Info;
    EXPECT_EQ(SUPER_RESOLUTION_PROVIDER_UNKNOWN, Info.Provider);
    SuperResolutionInfo Other = Info;
    Other.Provider            = SUPER_RESOLUTION_PROVIDER_FSR;
    EXPECT_FALSE(Info == Other);
    Info.Provider = Other.Provider;
    EXPECT_TRUE(Info == Other);
}

#if ARCHIVER_SUPPORTED
TEST(SuperResolutionTest, ArchivedFSR)
{
    auto* pEnv             = GPUTestingEnvironment::GetInstance();
    auto* pDevice          = pEnv->GetDevice();
    auto* pArchiverFactory = pEnv->GetArchiverFactory();
    if (pArchiverFactory == nullptr)
        GTEST_SKIP() << "Archiver library is not loaded";

    RefCntAutoPtr<IDearchiver> pDearchiver;
    pDevice->GetEngineFactory()->CreateDearchiver(DearchiverCreateInfo{}, &pDearchiver);
    ASSERT_NE(pDearchiver, nullptr);

    RefCntAutoPtr<ISuperResolutionFactory> pFactory;
    {
        // The factory must retain the dearchiver and own the PSO names.
        std::string                  EASUPSOName = "Archived FSR EASU";
        std::string                  RCASPSOName = "Archived FSR RCAS";
        SuperResolutionFSRCreateInfo FSRCreateInfo;
        FSRCreateInfo.pDearchiver = pDearchiver;
        FSRCreateInfo.EASUPSOName = EASUPSOName.c_str();
        FSRCreateInfo.RCASPSOName = RCASPSOName.c_str();
        SuperResolutionFactoryCreateInfo CreateInfo;
        CreateInfo.pDevice        = pDevice;
        CreateInfo.pFSRCreateInfo = &FSRCreateInfo;
        LoadAndCreateSuperResolutionFactory(CreateInfo, &pFactory);
    }
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());
    const auto FSRVariant = std::find_if(Variants.begin(), Variants.end(), [](const SuperResolutionInfo& Info) {
        return strcmp(Info.Name, "Software: FSR Spatial") == 0;
    });
    if (FSRVariant == Variants.end())
        GTEST_SKIP() << "FSR is disabled";

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    SuperResolutionDesc Desc;
    Desc.Name         = "Archived FSR test";
    Desc.VariantId    = FSRVariant->VariantId;
    Desc.InputWidth   = 4;
    Desc.InputHeight  = 4;
    Desc.OutputWidth  = 8;
    Desc.OutputHeight = 8;
    Desc.ColorFormat  = TEX_FORMAT_RGBA8_UNORM;
    Desc.OutputFormat = TEX_FORMAT_RGBA8_UNORM;

    // Missing archives must fail without throwing through the public API or
    // caching the incomplete pipeline pair.
    RefCntAutoPtr<ISuperResolution> pUpscaler;
    {
        TestingEnvironment::ErrorScope ExpectedErrors{"Failed to create FSR pipeline states"};
        ASSERT_NO_THROW(pFactory->CreateSuperResolution(Desc, &pUpscaler));
        EXPECT_EQ(pUpscaler, nullptr);
    }

    RefCntAutoPtr<ISerializationDevice> pSerializationDevice;
    pArchiverFactory->CreateSerializationDevice(SerializationDeviceCreateInfo{}, &pSerializationDevice);
    ASSERT_NE(pSerializationDevice, nullptr);
    const auto DeviceFlags = RenderDeviceTypeToArchiveDataFlag(pDevice->GetDeviceInfo().Type);
    if ((pSerializationDevice->GetSerializationDeviceInfo().SupportedArchiveTargets & DeviceFlags) == 0)
        GTEST_SKIP() << "Current device is not supported by the serialization device";

    RefCntAutoPtr<IArchiver> pArchiver;
    pArchiverFactory->CreateArchiver(pSerializationDevice, &pArchiver);
    ASSERT_NE(pArchiver, nullptr);

    // Small shaders with the FSR resource layout exercise archived PSO creation
    // and both execution paths without duplicating the FSR algorithm.
    constexpr char VSSource[] = R"(
float4 main(uint VertexId : SV_VertexID) : SV_Position
{
    return float4(VertexId == 2 ? 3.0 : -1.0, VertexId == 1 ? 3.0 : -1.0, 0.0, 1.0);
}
)";
    constexpr char PSSource[] = R"(
cbuffer cbFSRAttribs
{
    uint4 EASUConstants[4];
    uint4 RCASConstants;
    float4 SourceSize;
};
Texture2D<float4> g_TextureSource;
SamplerState g_TextureSource_sampler;
float4 EASU(float4 Position : SV_Position) : SV_Target
{
    return g_TextureSource.SampleLevel(g_TextureSource_sampler, Position.xy * SourceSize.zw, 0.0);
}
float4 RCAS(float4 Position : SV_Position) : SV_Target
{
    int2 Coord = clamp(int2(Position.xy), int2(0, 0), int2(SourceSize.xy) - 1);
    return g_TextureSource.Load(int3(Coord, 0));
}
)";

    ShaderCreateInfo ShaderCI;
    ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
    ShaderCI.EntryPoint     = "main";
    ShaderCI.Source         = VSSource;
    ShaderCI.Desc           = {"Archived FSR VS", SHADER_TYPE_VERTEX, true};
    RefCntAutoPtr<IShader> pVS;
    pSerializationDevice->CreateShader(ShaderCI, ShaderArchiveInfo{DeviceFlags}, &pVS);
    ASSERT_NE(pVS, nullptr);

    for (bool Sharpening : {false, true})
    {
        ShaderCI.Source     = PSSource;
        ShaderCI.EntryPoint = Sharpening ? "RCAS" : "EASU";
        ShaderCI.Desc       = {Sharpening ? "Archived FSR RCAS PS" : "Archived FSR EASU PS", SHADER_TYPE_PIXEL, true};
        RefCntAutoPtr<IShader> pPS;
        pSerializationDevice->CreateShader(ShaderCI, ShaderArchiveInfo{DeviceFlags}, &pPS);
        ASSERT_NE(pPS, nullptr);

        PipelineResourceLayoutDescX ResourceLayout;
        ResourceLayout
            .SetDefaultVariableType(SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
            .AddVariable(SHADER_TYPE_PIXEL, "cbFSRAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE);
        if (Sharpening)
            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureSource", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE);
        else
            ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_TextureSource", Sam_PointClamp);

        GraphicsPipelineStateCreateInfoX PSOCI{Sharpening ? "Archived FSR RCAS" : "Archived FSR EASU"};
        PSOCI
            .AddShader(pVS)
            .AddShader(pPS)
            .AddRenderTarget(TEX_FORMAT_RGBA8_UNORM)
            .SetRasterizerDesc(RasterizerStateDesc{FILL_MODE_SOLID, CULL_MODE_NONE})
            .SetDepthStencilDesc(DepthStencilStateDesc{False, False})
            .SetResourceLayout(ResourceLayout);
        RefCntAutoPtr<IPipelineState> pPSO;
        pSerializationDevice->CreateGraphicsPipelineState(PSOCI, PipelineStateArchiveInfo{PSO_ARCHIVE_FLAG_NONE, DeviceFlags}, &pPSO);
        ASSERT_NE(pPSO, nullptr);
        ASSERT_TRUE(pArchiver->AddPipelineState(pPSO));
    }

    constexpr Uint32         ContentVersion = 1;
    RefCntAutoPtr<IDataBlob> pArchive;
    ASSERT_TRUE(pArchiver->SerializeToBlob(ContentVersion, &pArchive));
    ASSERT_NE(pArchive, nullptr);
    ASSERT_TRUE(pDearchiver->LoadArchive(pArchive, ContentVersion));
    pDearchiver.Release();

    TextureDesc InputDesc;
    InputDesc.Name      = "Archived FSR input";
    InputDesc.Type      = RESOURCE_DIM_TEX_2D;
    InputDesc.Width     = Desc.InputWidth;
    InputDesc.Height    = Desc.InputHeight;
    InputDesc.Format    = Desc.ColorFormat;
    InputDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    RefCntAutoPtr<ITexture> pInput;
    pDevice->CreateTexture(InputDesc, nullptr, &pInput);
    ASSERT_NE(pInput, nullptr);
    auto*       pContext  = pEnv->GetDeviceContext();
    const float Color[]   = {0.25f, 0.5f, 0.75f, 1.0f};
    auto*       pInputRTV = pInput->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    pContext->SetRenderTargets(1, &pInputRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->ClearRenderTarget(pInputRTV, Color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    // Keep the first format's upscaler alive while unpacking the second format.
    std::vector<RefCntAutoPtr<ISuperResolution>> Upscalers;
    for (TEXTURE_FORMAT Format : {TEX_FORMAT_RGBA8_UNORM, TEX_FORMAT_RGBA16_FLOAT})
    {
        for (bool Sharpening : {false, true})
        {
            Desc.OutputFormat = Format;
            Desc.Flags        = Sharpening ? SUPER_RESOLUTION_FLAG_ENABLE_SHARPENING : SUPER_RESOLUTION_FLAG_NONE;
            pUpscaler.Release();
            pFactory->CreateSuperResolution(Desc, &pUpscaler);
            ASSERT_NE(pUpscaler, nullptr);

            TextureDesc OutputDesc = InputDesc;
            OutputDesc.Name        = "Archived FSR output";
            OutputDesc.Width       = Desc.OutputWidth;
            OutputDesc.Height      = Desc.OutputHeight;
            OutputDesc.Format      = Format;
            RefCntAutoPtr<ITexture> pOutput;
            pDevice->CreateTexture(OutputDesc, nullptr, &pOutput);
            ASSERT_NE(pOutput, nullptr);

            ExecuteSuperResolutionAttribs Attribs;
            Attribs.pContext           = pContext;
            Attribs.pColorTextureSRV   = pInput->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
            Attribs.pOutputTextureView = pOutput->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
            Attribs.Sharpness          = 0.5f;
            EXPECT_TRUE(pUpscaler->Execute(Attribs));
            Upscalers.push_back(pUpscaler);
        }
    }
    pContext->Flush();
    pContext->WaitForIdle();
}
#endif

TEST(SuperResolutionTest, QuerySourceSettings)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    if (NumVariants == 0)
    {
        GTEST_SKIP() << "No super resolution variants available on this device";
    }

    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    for (Uint32 VariantIdx = 0; VariantIdx < NumVariants; ++VariantIdx)
    {
        SuperResolutionSourceSettingsAttribs Attribs;
        Attribs.VariantId        = Variants[VariantIdx].VariantId;
        Attribs.OutputWidth      = 1920;
        Attribs.OutputHeight     = 1080;
        Attribs.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED;
        Attribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
        Attribs.Flags            = SUPER_RESOLUTION_FLAG_NONE;

        SuperResolutionSourceSettings Settings;
        EXPECT_EQ(pFactory->GetSourceSettings(Attribs, Settings), SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_SUCCESS) << "Variant " << Variants[VariantIdx].Name;

        EXPECT_GT(Settings.OptimalInputWidth, 0u) << "Variant " << Variants[VariantIdx].Name;
        EXPECT_GT(Settings.OptimalInputHeight, 0u) << "Variant " << Variants[VariantIdx].Name;
        EXPECT_LE(Settings.OptimalInputWidth, 1920u) << "Variant " << Variants[VariantIdx].Name;
        EXPECT_LE(Settings.OptimalInputHeight, 1080u) << "Variant " << Variants[VariantIdx].Name;
        EXPECT_LE(Settings.MinInputWidth, Settings.OptimalInputWidth) << "Variant " << Variants[VariantIdx].Name;
        EXPECT_LE(Settings.MinInputHeight, Settings.OptimalInputHeight) << "Variant " << Variants[VariantIdx].Name;
        EXPECT_GE(Settings.MaxInputWidth, Settings.OptimalInputWidth) << "Variant " << Variants[VariantIdx].Name;
        EXPECT_GE(Settings.MaxInputHeight, Settings.OptimalInputHeight) << "Variant " << Variants[VariantIdx].Name;
    }

    // Every optimization type either returns its own settings or is unsupported with zero settings; an unavailable
    // type must not be silently replaced by another one. Available types produce monotonically decreasing
    // input resolution (enum is ordered from MAX_QUALITY=0 to MAX_PERFORMANCE; NATIVE is checked separately).
    for (const SuperResolutionInfo& Variant : Variants)
    {
        Uint32 PrevWidth = 0;
        Uint32 Widths[SUPER_RESOLUTION_OPTIMIZATION_TYPE_COUNT]{};
        for (Uint8 OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_MAX_QUALITY; OptimizationType < SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE; ++OptimizationType)
        {
            SuperResolutionSourceSettingsAttribs Attribs;
            Attribs.VariantId        = Variant.VariantId;
            Attribs.OutputWidth      = 1920;
            Attribs.OutputHeight     = 1080;
            Attribs.OptimizationType = static_cast<SUPER_RESOLUTION_OPTIMIZATION_TYPE>(OptimizationType);
            Attribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
            Attribs.Flags            = SUPER_RESOLUTION_FLAG_NONE;

            SuperResolutionSourceSettings                 Settings;
            const SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS Status = pFactory->GetSourceSettings(Attribs, Settings);
            if (Status != SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_SUCCESS)
            {
                EXPECT_EQ(Status, SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_UNSUPPORTED) << Variant.Name << " OptimizationType " << Uint32{OptimizationType};
                EXPECT_EQ(Settings.OptimalInputWidth, 0u) << Variant.Name << " OptimizationType " << Uint32{OptimizationType};
                EXPECT_EQ(Settings.OptimalInputHeight, 0u) << Variant.Name << " OptimizationType " << Uint32{OptimizationType};
                continue;
            }

            EXPECT_GT(Settings.OptimalInputWidth, 0u) << Variant.Name << " OptimizationType " << Uint32{OptimizationType};
            if (PrevWidth > 0)
                EXPECT_LE(Settings.OptimalInputWidth, PrevWidth) << Variant.Name << " OptimizationType " << Uint32{OptimizationType};
            PrevWidth                = Settings.OptimalInputWidth;
            Widths[OptimizationType] = Settings.OptimalInputWidth;
        }

        // Before exact queries, an unavailable DLSS MAX_QUALITY (UltraQuality) returned the HIGH_QUALITY
        // resolution. Other providers (e.g. DirectSR FSR 3.1) may legitimately report equal sizes.
        const bool IsDLSS = Variant.Provider == SUPER_RESOLUTION_PROVIDER_DLSS;
        if (IsDLSS && Widths[SUPER_RESOLUTION_OPTIMIZATION_TYPE_MAX_QUALITY] != 0 && Widths[SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_QUALITY] != 0)
            EXPECT_GT(Widths[SUPER_RESOLUTION_OPTIMIZATION_TYPE_MAX_QUALITY], Widths[SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_QUALITY]) << Variant.Name;
    }

    // NATIVE is never substituted with a smaller input: it either renders at the output resolution, or it is
    // unsupported. Variants that do not report native resolution support never provide it.
    for (const SuperResolutionInfo& Variant : Variants)
    {
        SuperResolutionSourceSettingsAttribs Attribs;
        Attribs.VariantId        = Variant.VariantId;
        Attribs.OutputWidth      = 1920;
        Attribs.OutputHeight     = 1080;
        Attribs.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE;
        Attribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
        Attribs.Flags            = SUPER_RESOLUTION_FLAG_NONE;

        SuperResolutionSourceSettings                 Settings;
        const SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS Status = pFactory->GetSourceSettings(Attribs, Settings);

        const bool NativeResolutionSupported = Variant.Type == SUPER_RESOLUTION_TYPE_TEMPORAL &&
            (Variant.TemporalCapFlags & SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE_RESOLUTION) != 0;
        if (!NativeResolutionSupported)
            EXPECT_EQ(Status, SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_UNSUPPORTED) << Variant.Name;

        if (Status != SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_SUCCESS)
        {
            EXPECT_EQ(Status, SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_UNSUPPORTED) << Variant.Name;
            EXPECT_EQ(Settings.OptimalInputWidth, 0u) << Variant.Name;
            EXPECT_EQ(Settings.OptimalInputHeight, 0u) << Variant.Name;
            continue;
        }

        EXPECT_EQ(Settings.OptimalInputWidth, Attribs.OutputWidth) << Variant.Name;
        EXPECT_EQ(Settings.OptimalInputHeight, Attribs.OutputHeight) << Variant.Name;
        EXPECT_EQ(Settings.MinInputWidth, Attribs.OutputWidth) << Variant.Name;
        EXPECT_EQ(Settings.MinInputHeight, Attribs.OutputHeight) << Variant.Name;
        EXPECT_EQ(Settings.MaxInputWidth, Attribs.OutputWidth) << Variant.Name;
        EXPECT_EQ(Settings.MaxInputHeight, Attribs.OutputHeight) << Variant.Name;
    }
}

TEST(SuperResolutionTest, QuerySourceSettingsRejectsInvalidAttribs)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    if (NumVariants == 0)
    {
        GTEST_SKIP() << "No super resolution variants available on this device";
    }

    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    SuperResolutionSourceSettingsAttribs ValidAttribs;
    ValidAttribs.VariantId        = Variants[0].VariantId;
    ValidAttribs.OutputWidth      = 1920;
    ValidAttribs.OutputHeight     = 1080;
    ValidAttribs.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED;
    ValidAttribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;

    auto ExpectRejected = [&](const SuperResolutionSourceSettingsAttribs& Attribs, const char* Case) {
        SuperResolutionSourceSettings Settings;
        Settings.OptimalInputWidth = 1;
        EXPECT_EQ(pFactory->GetSourceSettings(Attribs, Settings), SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_ERROR) << Case;
        EXPECT_EQ(Settings.OptimalInputWidth, 0u) << Case;
        EXPECT_EQ(Settings.OptimalInputHeight, 0u) << Case;
        EXPECT_EQ(Settings.MaxInputWidth, 0u) << Case;
    };

    SuperResolutionSourceSettingsAttribs UnknownVariant = ValidAttribs;
    UnknownVariant.VariantId                            = IID_Unknown;
    ExpectRejected(UnknownVariant, "unknown variant");

    SuperResolutionSourceSettingsAttribs ZeroWidth = ValidAttribs;
    ZeroWidth.OutputWidth                          = 0;
    ExpectRejected(ZeroWidth, "zero output width");

    SuperResolutionSourceSettingsAttribs ZeroHeight = ValidAttribs;
    ZeroHeight.OutputHeight                         = 0;
    ExpectRejected(ZeroHeight, "zero output height");

    SuperResolutionSourceSettingsAttribs InvalidType = ValidAttribs;
    InvalidType.OptimizationType                     = SUPER_RESOLUTION_OPTIMIZATION_TYPE_COUNT;
    ExpectRejected(InvalidType, "invalid optimization type");
}

TEST(SuperResolutionTest, CreateTemporalUpscaler)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    if (NumVariants == 0)
    {
        GTEST_SKIP() << "No super resolution variants available on this device";
    }

    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    const auto* pTemporalInfo = FindVariantByType(Variants.data(), NumVariants, SUPER_RESOLUTION_TYPE_TEMPORAL);
    if (pTemporalInfo == nullptr)
    {
        GTEST_SKIP() << "Temporal super resolution is not supported by this device";
    }

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    // Query optimal input resolution
    SuperResolutionSourceSettingsAttribs QueryAttribs;
    QueryAttribs.VariantId        = pTemporalInfo->VariantId;
    QueryAttribs.OutputWidth      = 1920;
    QueryAttribs.OutputHeight     = 1080;
    QueryAttribs.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED;
    QueryAttribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
    QueryAttribs.Flags            = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;

    SuperResolutionSourceSettings SourceSettings;
    ASSERT_EQ(pFactory->GetSourceSettings(QueryAttribs, SourceSettings), SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_SUCCESS);
    ASSERT_GT(SourceSettings.OptimalInputWidth, 0u);
    ASSERT_GT(SourceSettings.OptimalInputHeight, 0u);

    SuperResolutionDesc Desc;
    Desc.Name             = "Test Temporal Upscaler";
    Desc.VariantId        = pTemporalInfo->VariantId;
    Desc.OutputWidth      = QueryAttribs.OutputWidth;
    Desc.OutputHeight     = QueryAttribs.OutputHeight;
    Desc.OutputFormat     = QueryAttribs.OutputFormat;
    Desc.InputWidth       = SourceSettings.OptimalInputWidth;
    Desc.InputHeight      = SourceSettings.OptimalInputHeight;
    Desc.ColorFormat      = TEX_FORMAT_RGBA16_FLOAT;
    Desc.DepthFormat      = TEX_FORMAT_R32_FLOAT;
    Desc.MotionFormat     = TEX_FORMAT_RG16_FLOAT;
    Desc.Flags            = QueryAttribs.Flags;
    Desc.OptimizationType = QueryAttribs.OptimizationType;

    RefCntAutoPtr<ISuperResolution> pUpscaler;
    pFactory->CreateSuperResolution(Desc, &pUpscaler);
    ASSERT_NE(pUpscaler, nullptr) << "Failed to create temporal super resolution upscaler";

    const auto& RetDesc = pUpscaler->GetDesc();
    EXPECT_EQ(RetDesc.VariantId, pTemporalInfo->VariantId);
    EXPECT_EQ(RetDesc.OutputWidth, 1920u);
    EXPECT_EQ(RetDesc.OutputHeight, 1080u);
    EXPECT_EQ(RetDesc.InputWidth, SourceSettings.OptimalInputWidth);
    EXPECT_EQ(RetDesc.InputHeight, SourceSettings.OptimalInputHeight);
    EXPECT_EQ(RetDesc.OptimizationType, QueryAttribs.OptimizationType);

    // Temporal upscaler should return non-trivial jitter pattern (Halton sequence)
    float JitterX = 0.0f, JitterY = 0.0f;
    pUpscaler->GetJitterOffset(0, JitterX, JitterY);
    EXPECT_TRUE(JitterX != 0.0f || JitterY != 0.0f);

    // Verify a few frames produce different jitter values
    float PrevJitterX = JitterX, PrevJitterY = JitterY;
    pUpscaler->GetJitterOffset(1, JitterX, JitterY);
    EXPECT_TRUE(JitterX != PrevJitterX || JitterY != PrevJitterY);
}

// The Vulkan shaders of AMD FSR 4.1.2 write three components to RGBA16F images, which the validation layers report.
static std::unique_ptr<TestingEnvironment::IgnoredErrorScope> IgnoreFSRShaderErrors(const INTERFACE_ID& VariantId)
{
    if (VariantId != VariantId_FSRTemporal || !GPUTestingEnvironment::GetInstance()->GetDevice()->GetDeviceInfo().IsVulkanDevice())
        return nullptr;
    return std::make_unique<TestingEnvironment::IgnoredErrorScope>(std::vector<std::string>{"VUID-vkCmdDispatch-OpImageWrite-08795"});
}

// Queries the source settings of the optimization type for the temporal variant, creates an upscaler
// with them and executes two frames, the first one with history reset.
static void ExecuteTemporalUpscaler(ISuperResolutionFactory* pFactory, const SuperResolutionInfo& TemporalInfo, SUPER_RESOLUTION_OPTIMIZATION_TYPE OptimizationType)
{
    const auto IgnoredErrors = IgnoreFSRShaderErrors(TemporalInfo.VariantId);

    auto* pEnv    = GPUTestingEnvironment::GetInstance();
    auto* pDevice = pEnv->GetDevice();

    // Query optimal input resolution
    SuperResolutionSourceSettingsAttribs QueryAttribs{};
    QueryAttribs.VariantId        = TemporalInfo.VariantId;
    QueryAttribs.OutputWidth      = 1920;
    QueryAttribs.OutputHeight     = 1080;
    QueryAttribs.OptimizationType = OptimizationType;
    QueryAttribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
    QueryAttribs.Flags            = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;

    SuperResolutionSourceSettings SourceSettings{};
    ASSERT_EQ(pFactory->GetSourceSettings(QueryAttribs, SourceSettings), SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_SUCCESS);
    ASSERT_GT(SourceSettings.OptimalInputWidth, 0u);
    ASSERT_GT(SourceSettings.OptimalInputHeight, 0u);

    // Create upscaler
    SuperResolutionDesc UpscalerDesc{};
    UpscalerDesc.Name             = "Test Temporal Execute Upscaler";
    UpscalerDesc.VariantId        = TemporalInfo.VariantId;
    UpscalerDesc.OutputWidth      = QueryAttribs.OutputWidth;
    UpscalerDesc.OutputHeight     = QueryAttribs.OutputHeight;
    UpscalerDesc.OutputFormat     = QueryAttribs.OutputFormat;
    UpscalerDesc.InputWidth       = SourceSettings.OptimalInputWidth;
    UpscalerDesc.InputHeight      = SourceSettings.OptimalInputHeight;
    UpscalerDesc.ColorFormat      = TEX_FORMAT_RGBA16_FLOAT;
    UpscalerDesc.DepthFormat      = TEX_FORMAT_R32_FLOAT;
    UpscalerDesc.MotionFormat     = TEX_FORMAT_RG16_FLOAT;
    UpscalerDesc.Flags            = QueryAttribs.Flags;
    UpscalerDesc.OptimizationType = QueryAttribs.OptimizationType;

    RefCntAutoPtr<ISuperResolution> pUpscaler;
    pFactory->CreateSuperResolution(UpscalerDesc, &pUpscaler);
    ASSERT_NE(pUpscaler, nullptr);


    // Create input color texture
    TextureDesc ColorTexDesc;
    ColorTexDesc.Name      = "SR Color Input";
    ColorTexDesc.Type      = RESOURCE_DIM_TEX_2D;
    ColorTexDesc.Width     = SourceSettings.OptimalInputWidth;
    ColorTexDesc.Height    = SourceSettings.OptimalInputHeight;
    ColorTexDesc.Format    = TEX_FORMAT_RGBA16_FLOAT;
    ColorTexDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    ColorTexDesc.Usage     = USAGE_DEFAULT;

    RefCntAutoPtr<ITexture> pColorTex;
    pDevice->CreateTexture(ColorTexDesc, nullptr, &pColorTex);
    ASSERT_NE(pColorTex, nullptr);

    // Create depth texture
    TextureDesc DepthTexDesc;
    DepthTexDesc.Name      = "SR Depth Input";
    DepthTexDesc.Type      = RESOURCE_DIM_TEX_2D;
    DepthTexDesc.Width     = SourceSettings.OptimalInputWidth;
    DepthTexDesc.Height    = SourceSettings.OptimalInputHeight;
    DepthTexDesc.Format    = TEX_FORMAT_D32_FLOAT;
    DepthTexDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL;
    DepthTexDesc.Usage     = USAGE_DEFAULT;

    RefCntAutoPtr<ITexture> pDepthTex;
    pDevice->CreateTexture(DepthTexDesc, nullptr, &pDepthTex);
    ASSERT_NE(pDepthTex, nullptr);

    // Create motion vectors texture
    TextureDesc MotionTexDesc;
    MotionTexDesc.Name      = "SR Motion Vectors";
    MotionTexDesc.Type      = RESOURCE_DIM_TEX_2D;
    MotionTexDesc.Width     = SourceSettings.OptimalInputWidth;
    MotionTexDesc.Height    = SourceSettings.OptimalInputHeight;
    MotionTexDesc.Format    = TEX_FORMAT_RG16_FLOAT;
    MotionTexDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    MotionTexDesc.Usage     = USAGE_DEFAULT;

    RefCntAutoPtr<ITexture> pMotionTex;
    pDevice->CreateTexture(MotionTexDesc, nullptr, &pMotionTex);
    ASSERT_NE(pMotionTex, nullptr);

    // Create output texture
    TextureDesc OutputTexDesc{};
    OutputTexDesc.Name      = "SR Output";
    OutputTexDesc.Type      = RESOURCE_DIM_TEX_2D;
    OutputTexDesc.Width     = QueryAttribs.OutputWidth;
    OutputTexDesc.Height    = QueryAttribs.OutputHeight;
    OutputTexDesc.Format    = TEX_FORMAT_RGBA16_FLOAT;
    OutputTexDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
    OutputTexDesc.Usage     = USAGE_DEFAULT;

    RefCntAutoPtr<ITexture> pOutputTex;
    pDevice->CreateTexture(OutputTexDesc, nullptr, &pOutputTex);
    ASSERT_NE(pOutputTex, nullptr);

    // Execute temporal upscaling with reset
    auto* pContext = pEnv->GetDeviceContext();

    ExecuteSuperResolutionAttribs Attribs;
    Attribs.pContext           = pContext;
    Attribs.pColorTextureSRV   = pColorTex->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    Attribs.pDepthTextureSRV   = pDepthTex->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    Attribs.pMotionVectorsSRV  = pMotionTex->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    Attribs.pOutputTextureView = pOutputTex->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS);
    Attribs.JitterX            = 0.0f;
    Attribs.JitterY            = 0.0f;
    Attribs.MotionVectorScaleX = 1.0f;
    Attribs.MotionVectorScaleY = 1.0f;
    Attribs.ExposureScale      = 1.0f;
    Attribs.Sharpness          = 0.5f;
    Attribs.CameraNear         = 0.1f;
    Attribs.CameraFar          = 1000.0f;
    Attribs.CameraFovAngleVert = 1.0472f; // ~60 degrees

    Attribs.TimeDeltaInSeconds = 0.016f;
    Attribs.ResetHistory       = true;

    // DLSS and FSR flush the context, which is not possible for deferred contexts
    if ((TemporalInfo.VariantId == VariantId_DLSS || TemporalInfo.VariantId == VariantId_FSRTemporal) && pEnv->GetNumDeferredContexts() > 0)
    {
        IDeviceContext* pDeferredCtx = pEnv->GetDeferredContext(0);
        pDeferredCtx->Begin(0);
        Attribs.pContext = pDeferredCtx;
        {
            TestingEnvironment::ErrorScope ExpectedErrors{"requires an immediate context"};
            EXPECT_FALSE(pUpscaler->Execute(Attribs));
        }
        Attribs.pContext = pContext;

        RefCntAutoPtr<ICommandList> pCmdList;
        pDeferredCtx->FinishCommandList(&pCmdList);
        ICommandList* pCmdLists[] = {pCmdList};
        pContext->ExecuteCommandLists(1, pCmdLists);
        pDeferredCtx->FinishFrame();
    }

    EXPECT_TRUE(pUpscaler->Execute(Attribs));

    // Execute a second frame without reset
    Attribs.JitterX      = -0.25f;
    Attribs.JitterY      = 0.25f;
    Attribs.ResetHistory = False;
    EXPECT_TRUE(pUpscaler->Execute(Attribs));

    pContext->Flush();
    pContext->WaitForIdle();
}

TEST(SuperResolutionTest, ExecuteTemporalUpscaler)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    if (NumVariants == 0)
    {
        GTEST_SKIP() << "No super resolution variants available on this device";
    }

    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    if (FindVariantByType(Variants.data(), NumVariants, SUPER_RESOLUTION_TYPE_TEMPORAL) == nullptr)
    {
        GTEST_SKIP() << "Temporal super resolution is not supported by this device";
    }

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    for (const SuperResolutionInfo& Variant : Variants)
    {
        if (Variant.Type != SUPER_RESOLUTION_TYPE_TEMPORAL)
            continue;
        SCOPED_TRACE(Variant.Name);
        ExecuteTemporalUpscaler(pFactory, Variant, SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED);
    }
}

// The upscaler creates its backend feature with the native resolution type (e.g. DLAA) on the first execution.
TEST(SuperResolutionTest, ExecuteNativeResolutionUpscaler)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    const auto NativeIt = std::find_if(Variants.begin(), Variants.end(), [](const SuperResolutionInfo& Variant) {
        return Variant.Type == SUPER_RESOLUTION_TYPE_TEMPORAL && (Variant.TemporalCapFlags & SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE_RESOLUTION) != 0;
    });
    if (NativeIt == Variants.end())
    {
        GTEST_SKIP() << "Native resolution super resolution is not supported by this device";
    }

    SuperResolutionSourceSettingsAttribs QueryAttribs;
    QueryAttribs.VariantId        = NativeIt->VariantId;
    QueryAttribs.OutputWidth      = 1920;
    QueryAttribs.OutputHeight     = 1080;
    QueryAttribs.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE;
    QueryAttribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
    QueryAttribs.Flags            = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;

    SuperResolutionSourceSettings SourceSettings;
    if (pFactory->GetSourceSettings(QueryAttribs, SourceSettings) == SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_UNSUPPORTED)
    {
        GTEST_SKIP() << NativeIt->Name << " does not provide native resolution for 1920x1080 output";
    }

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    ExecuteTemporalUpscaler(pFactory, *NativeIt, SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE);
}

static float PatternValue(float X, float Y)
{
    // Slanted bars about two input pixels wide are aliased in every single input frame.
    return std::sin(1.45f * X + 0.55f * Y) > 0.f ? 0.8f : 0.2f;
}

// Upscales a foreground square that moves in front of a background that moves in the opposite direction, so that
// the result depends on the depth, and returns the last output. The depth is the same for all depth formats.
static void UpscaleWithDepthFormat(ISuperResolutionFactory* pFactory, const SuperResolutionInfo& Variant, TEXTURE_FORMAT DepthFormat, bool IsDepthBuffer, bool SwapDepth, std::vector<float4>& Output)
{
    constexpr Uint32 InputWidth      = 320;
    constexpr Uint32 InputHeight     = 180;
    constexpr Uint32 OutputWidth     = 640;
    constexpr Uint32 OutputHeight    = 360;
    constexpr Uint32 NumFrames       = 8;
    constexpr Uint16 ForegroundDepth = 0x4000;
    constexpr Uint16 BackgroundDepth = 0xE000;

    auto* pEnv     = GPUTestingEnvironment::GetInstance();
    auto* pDevice  = pEnv->GetDevice();
    auto* pContext = pEnv->GetDeviceContext();

    auto IgnoredErrors = IgnoreFSRShaderErrors(Variant.VariantId);
    if (!IgnoredErrors && pDevice->GetDeviceInfo().IsVulkanDevice())
    {
        // DLSS does not transition some of its internal images from the undefined layout, as ray reconstruction,
        // see RayReconstructionTest.
        IgnoredErrors = std::make_unique<TestingEnvironment::IgnoredErrorScope>(std::vector<std::string>{
            "VUID-vkCmdDraw-None-09600",
            "[nv.ngx.dlss.resource]",
            "to be in layout VK_IMAGE_LAYOUT_GENERAL--instead, current layout is VK_IMAGE_LAYOUT_UNDEFINED",
        });
    }

    const BIND_FLAGS DepthBind = IsDepthBuffer ? BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL : BIND_SHADER_RESOURCE;
    const bool       Is16Bit   = GetTextureFormatAttribs(DepthFormat).ComponentSize == 2;

    SuperResolutionDesc Desc;
    Desc.Name             = "Depth format test";
    Desc.VariantId        = Variant.VariantId;
    Desc.InputWidth       = InputWidth;
    Desc.InputHeight      = InputHeight;
    Desc.OutputWidth      = OutputWidth;
    Desc.OutputHeight     = OutputHeight;
    Desc.OutputFormat     = TEX_FORMAT_RGBA32_FLOAT;
    Desc.ColorFormat      = TEX_FORMAT_RGBA32_FLOAT;
    Desc.DepthFormat      = GetDefaultTextureViewFormat(DepthFormat, TEXTURE_VIEW_SHADER_RESOURCE, DepthBind);
    Desc.MotionFormat     = TEX_FORMAT_RG32_FLOAT;
    Desc.Flags            = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
    Desc.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_PERFORMANCE;

    RefCntAutoPtr<ISuperResolution> pUpscaler;
    pFactory->CreateSuperResolution(Desc, &pUpscaler);
    ASSERT_NE(pUpscaler, nullptr);

    auto CreateTexture = [&](const char* Name, Uint32 Width, Uint32 Height, TEXTURE_FORMAT Format, BIND_FLAGS BindFlags, const void* pData, size_t TexelSize) {
        TextureDesc TexDesc;
        TexDesc.Name      = Name;
        TexDesc.Type      = RESOURCE_DIM_TEX_2D;
        TexDesc.Width     = Width;
        TexDesc.Height    = Height;
        TexDesc.Format    = Format;
        TexDesc.BindFlags = BindFlags;
        if (BindFlags == BIND_NONE)
        {
            TexDesc.Usage          = USAGE_STAGING;
            TexDesc.CPUAccessFlags = CPU_ACCESS_READ;
        }
        TextureSubResData       SubresData{pData, static_cast<Uint64>(Width * TexelSize)};
        TextureData             InitData{&SubresData, 1};
        RefCntAutoPtr<ITexture> pTexture;
        pDevice->CreateTexture(TexDesc, pData != nullptr ? &InitData : nullptr, &pTexture);
        return pTexture;
    };

    auto pOutput  = CreateTexture("Depth format test output", OutputWidth, OutputHeight, Desc.OutputFormat, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS, nullptr, 0);
    auto pStaging = CreateTexture("Depth format test staging", OutputWidth, OutputHeight, Desc.OutputFormat, BIND_NONE, nullptr, 0);
    ASSERT_TRUE(pOutput && pStaging);

    const float2 Velocity{1.5f, 0.75f};
    for (Uint32 Frame = 0; Frame < NumFrames; ++Frame)
    {
        float2 Jitter;
        pUpscaler->GetJitterOffset(Frame, Jitter.x, Jitter.y);

        constexpr size_t    NumPixels = size_t{InputWidth} * InputHeight;
        std::vector<float4> ColorData(NumPixels);
        std::vector<float2> MotionData(NumPixels);
        std::vector<float>  DepthData32(NumPixels);
        std::vector<Uint16> DepthData16(NumPixels);
        for (Uint32 y = 0; y < InputHeight; ++y)
        {
            for (Uint32 x = 0; x < InputWidth; ++x)
            {
                const float2 Pos          = float2{x + 0.5f, y + 0.5f} - Jitter;
                const float2 Offset       = Velocity * static_cast<float>(Frame);
                const float2 SquarePos    = Pos - Offset;
                const bool   IsForeground = SquarePos.x > 100.f && SquarePos.x < 200.f && SquarePos.y > 50.f && SquarePos.y < 120.f;
                const float2 PatternPos   = IsForeground ? SquarePos : Pos + Offset;
                const float  Value        = PatternValue(PatternPos.x, PatternPos.y);
                const Uint16 Depth        = IsForeground != SwapDepth ? ForegroundDepth : BackgroundDepth;
                const size_t Idx          = size_t{y} * InputWidth + x;

                ColorData[Idx] = IsForeground ? float4{Value, 0.1f, 0.1f, 1.f} : float4{0.1f, Value, Value, 1.f};
                // Motion vectors point from the current to the previous position.
                MotionData[Idx]  = IsForeground ? Velocity * -1.f : Velocity;
                DepthData16[Idx] = Depth;
                DepthData32[Idx] = static_cast<float>(Depth) / 65535.f;
            }
        }

        auto pColor  = CreateTexture("Depth format test color", InputWidth, InputHeight, Desc.ColorFormat, BIND_SHADER_RESOURCE, ColorData.data(), sizeof(float4));
        auto pMotion = CreateTexture("Depth format test motion", InputWidth, InputHeight, Desc.MotionFormat, BIND_SHADER_RESOURCE, MotionData.data(), sizeof(float2));
        auto pDepth  = Is16Bit ?
            CreateTexture("Depth format test depth", InputWidth, InputHeight, DepthFormat, DepthBind, DepthData16.data(), sizeof(Uint16)) :
            CreateTexture("Depth format test depth", InputWidth, InputHeight, DepthFormat, DepthBind, DepthData32.data(), sizeof(float));
        ASSERT_TRUE(pColor && pMotion && pDepth);

        ExecuteSuperResolutionAttribs Attribs;
        Attribs.pContext           = pContext;
        Attribs.pColorTextureSRV   = pColor->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        Attribs.pDepthTextureSRV   = pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        Attribs.pMotionVectorsSRV  = pMotion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        Attribs.pOutputTextureView = pOutput->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS);
        Attribs.JitterX            = Jitter.x;
        Attribs.JitterY            = Jitter.y;
        Attribs.CameraNear         = 0.1f;
        Attribs.CameraFar          = 1000.f;
        Attribs.CameraFovAngleVert = 1.0472f;
        Attribs.TimeDeltaInSeconds = 0.016f;
        Attribs.ResetHistory       = Frame == 0;

        // In two of three frames, the application manages the states. In one of them, the engine does not know the state of the depth texture.
        const bool ManualStates      = Frame % 3 != 0;
        const bool UnknownDepthState = Frame % 3 == 1;
        if (ManualStates)
        {
            const StateTransitionDesc Barriers[] = {
                {pColor, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
                {pMotion, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
                {pDepth, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
                {pOutput, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE},
            };
            pContext->TransitionResourceStates(_countof(Barriers), Barriers);
            if (UnknownDepthState)
                pDepth->SetState(RESOURCE_STATE_UNKNOWN);
            Attribs.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_NONE;
        }

        ASSERT_TRUE(pUpscaler->Execute(Attribs));
        if (ManualStates)
        {
            EXPECT_EQ(pDepth->GetState(), UnknownDepthState ? RESOURCE_STATE_UNKNOWN : RESOURCE_STATE_SHADER_RESOURCE);
            // The validation layers report an error if the depth texture is not in the state where the application left it.
            // In Direct3D, the message is only written to the debugger output and does not fail the test.
            const StateTransitionDesc Barrier{pDepth, RESOURCE_STATE_SHADER_RESOURCE, RESOURCE_STATE_COPY_DEST, STATE_TRANSITION_FLAG_UPDATE_STATE};
            pContext->TransitionResourceStates(1, &Barrier);
        }
        else
        {
            EXPECT_NE(pDepth->GetState() & RESOURCE_STATE_SHADER_RESOURCE, 0);
        }
        // The FFX runtime supports a limited number of frames in flight.
        pContext->WaitForIdle();
        pContext->FinishFrame();
    }

    CopyTextureAttribs CopyAttribs{pOutput, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, pStaging, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    pContext->CopyTexture(CopyAttribs);
    pContext->WaitForIdle();

    MappedTextureSubresource MappedData;
    pContext->MapTextureSubresource(pStaging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
    ASSERT_NE(MappedData.pData, nullptr);
    Output.resize(size_t{OutputWidth} * OutputHeight);
    for (Uint32 y = 0; y < OutputHeight; ++y)
        std::memcpy(&Output[size_t{y} * OutputWidth], static_cast<const Uint8*>(MappedData.pData) + y * MappedData.Stride, OutputWidth * sizeof(float4));
    pContext->UnmapTextureSubresource(pStaging, 0, 0);
}

static float GetMeanDifference(const std::vector<float4>& Lhs, const std::vector<float4>& Rhs)
{
    double Sum = 0;
    for (size_t i = 0; i < Lhs.size(); ++i)
        Sum += std::abs(Lhs[i].x - Rhs[i].x) + std::abs(Lhs[i].y - Rhs[i].y) + std::abs(Lhs[i].z - Rhs[i].z);
    return static_cast<float>(Sum / (Lhs.size() * 3));
}

// Checks that depth buffers, including typeless ones, give the same result as a color texture with the same depth.
TEST(SuperResolutionTest, TemporalDepthFormats)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());
    if (FindVariantByType(Variants.data(), NumVariants, SUPER_RESOLUTION_TYPE_TEMPORAL) == nullptr)
    {
        GTEST_SKIP() << "Temporal super resolution is not supported by this device";
    }

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    constexpr float MaxDifference = 1e-4f;

    struct FormatGroup
    {
        TEXTURE_FORMAT              ColorFormat;
        std::vector<TEXTURE_FORMAT> DepthFormats;
    };
    std::vector<FormatGroup> Groups = {
        {TEX_FORMAT_R32_FLOAT, {TEX_FORMAT_D32_FLOAT, TEX_FORMAT_R32_TYPELESS}},
        {TEX_FORMAT_R16_UNORM, {TEX_FORMAT_D16_UNORM, TEX_FORMAT_R16_TYPELESS}},
    };
    if (GPUTestingEnvironment::GetInstance()->GetDevice()->GetDeviceInfo().IsD3DDevice())
    {
        // In Direct3D, depth buffers can also be created with a color format
        for (FormatGroup& Group : Groups)
            Group.DepthFormats.push_back(Group.ColorFormat);
    }

    for (const SuperResolutionInfo& Variant : Variants)
    {
        if (Variant.Type != SUPER_RESOLUTION_TYPE_TEMPORAL)
            continue;

        for (const FormatGroup& Group : Groups)
        {
            std::vector<float4> Reference;
            UpscaleWithDepthFormat(pFactory, Variant, Group.ColorFormat, /*IsDepthBuffer = */ false, /*SwapDepth = */ false, Reference);
            ASSERT_FALSE(HasFatalFailure());

            {
                // Make sure that the output depends on the depth
                std::vector<float4> SwappedDepth;
                UpscaleWithDepthFormat(pFactory, Variant, Group.ColorFormat, /*IsDepthBuffer = */ false, /*SwapDepth = */ true, SwappedDepth);
                ASSERT_FALSE(HasFatalFailure());
                const float Difference = GetMeanDifference(SwappedDepth, Reference);
                LOG_INFO_MESSAGE(Variant.Name, ", ", GetTextureFormatAttribs(Group.ColorFormat).Name, " swapped: mean difference ", Difference);
                EXPECT_GT(Difference, MaxDifference * 2.f) << Variant.Name;
            }

            for (TEXTURE_FORMAT DepthFormat : Group.DepthFormats)
            {
                const char* FormatName = GetTextureFormatAttribs(DepthFormat).Name;
                SCOPED_TRACE(std::string{Variant.Name} + ", " + FormatName);

                std::vector<float4> Output;
                UpscaleWithDepthFormat(pFactory, Variant, DepthFormat, /*IsDepthBuffer = */ true, /*SwapDepth = */ false, Output);
                ASSERT_FALSE(HasFatalFailure());

                const float Difference = GetMeanDifference(Output, Reference);
                LOG_INFO_MESSAGE(Variant.Name, ", ", FormatName, ": mean difference ", Difference);
                EXPECT_LE(Difference, MaxDifference);
            }
        }
    }
}

struct FSRPatternAttribs
{
    float2 Velocity;
    float  JitterSign = 1.f;
    float  MotionSign = 1.f;
    bool   ReverseZ   = false;
    // Use a depth-stencil texture rather than a color one.
    bool DepthBuffer = false;
};

// Upscales an analytic pattern that moves by Velocity input pixels per frame, and returns
// the mean absolute error of the last output with respect to the pattern at the output resolution.
static void UpscaleFSRPattern(ISuperResolutionFactory* pFactory, const FSRPatternAttribs& TestAttribs, float& MeanError)
{
    constexpr Uint32 InputWidth   = 320;
    constexpr Uint32 InputHeight  = 180;
    constexpr Uint32 OutputWidth  = 640;
    constexpr Uint32 OutputHeight = 360;
    constexpr Uint32 NumFrames    = 48;
    constexpr Uint32 Border       = 48;
    constexpr float  Depth        = 0.5f;

    const auto IgnoredErrors = IgnoreFSRShaderErrors(VariantId_FSRTemporal);

    auto* pEnv     = GPUTestingEnvironment::GetInstance();
    auto* pDevice  = pEnv->GetDevice();
    auto* pContext = pEnv->GetDeviceContext();

    SuperResolutionDesc Desc;
    Desc.Name             = "FSR pattern test";
    Desc.VariantId        = VariantId_FSRTemporal;
    Desc.InputWidth       = InputWidth;
    Desc.InputHeight      = InputHeight;
    Desc.OutputWidth      = OutputWidth;
    Desc.OutputHeight     = OutputHeight;
    Desc.OutputFormat     = TEX_FORMAT_RGBA32_FLOAT;
    Desc.ColorFormat      = TEX_FORMAT_RGBA32_FLOAT;
    Desc.DepthFormat      = TEX_FORMAT_R32_FLOAT;
    Desc.MotionFormat     = TEX_FORMAT_RG32_FLOAT;
    Desc.Flags            = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
    Desc.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_PERFORMANCE;

    RefCntAutoPtr<ISuperResolution> pUpscaler;
    pFactory->CreateSuperResolution(Desc, &pUpscaler);
    ASSERT_NE(pUpscaler, nullptr);

    auto CreateTexture = [&](const char* Name, Uint32 Width, Uint32 Height, TEXTURE_FORMAT Format, BIND_FLAGS BindFlags) {
        TextureDesc TexDesc;
        TexDesc.Name      = Name;
        TexDesc.Type      = RESOURCE_DIM_TEX_2D;
        TexDesc.Width     = Width;
        TexDesc.Height    = Height;
        TexDesc.Format    = Format;
        TexDesc.BindFlags = BindFlags;
        if (BindFlags == BIND_NONE)
        {
            TexDesc.Usage          = USAGE_STAGING;
            TexDesc.CPUAccessFlags = CPU_ACCESS_READ;
        }
        RefCntAutoPtr<ITexture> pTexture;
        pDevice->CreateTexture(TexDesc, nullptr, &pTexture);
        return pTexture;
    };
    auto pColor   = CreateTexture("FSR pattern color", InputWidth, InputHeight, Desc.ColorFormat, BIND_SHADER_RESOURCE);
    auto pDepth   = TestAttribs.DepthBuffer ?
        CreateTexture("FSR pattern depth buffer", InputWidth, InputHeight, TEX_FORMAT_D32_FLOAT, BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL) :
        CreateTexture("FSR pattern depth", InputWidth, InputHeight, Desc.DepthFormat, BIND_SHADER_RESOURCE);
    auto pMotion  = CreateTexture("FSR pattern motion", InputWidth, InputHeight, Desc.MotionFormat, BIND_SHADER_RESOURCE);
    auto pOutput  = CreateTexture("FSR pattern output", OutputWidth, OutputHeight, Desc.OutputFormat, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS);
    auto pStaging = CreateTexture("FSR pattern staging", OutputWidth, OutputHeight, Desc.OutputFormat, BIND_NONE);
    ASSERT_TRUE(pColor && pDepth && pMotion && pOutput && pStaging);

    auto UpdateTexture = [&](ITexture* pTexture, const void* pData, size_t TexelSize) {
        const Box         Region{0, InputWidth, 0, InputHeight};
        TextureSubResData SubresData{pData, static_cast<Uint64>(InputWidth * TexelSize)};
        pContext->UpdateTexture(pTexture, 0, 0, Region, SubresData, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    };

    if (TestAttribs.DepthBuffer)
    {
        ITextureView* pDSV = pDepth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
        pContext->SetRenderTargets(0, nullptr, pDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        pContext->ClearDepthStencil(pDSV, CLEAR_DEPTH_FLAG, Depth, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    }
    else
    {
        const std::vector<float> DepthData(size_t{InputWidth} * InputHeight, Depth);
        UpdateTexture(pDepth, DepthData.data(), sizeof(float));
    }

    // Motion vectors point from the current to the previous position.
    const std::vector<float2> MotionData(size_t{InputWidth} * InputHeight, TestAttribs.Velocity * -1.f);
    UpdateTexture(pMotion, MotionData.data(), sizeof(float2));

    std::vector<float4> ColorData(size_t{InputWidth} * InputHeight);
    for (Uint32 Frame = 0; Frame < NumFrames; ++Frame)
    {
        const float2 Offset = TestAttribs.Velocity * static_cast<float>(Frame);

        float2 Jitter;
        pUpscaler->GetJitterOffset(Frame, Jitter.x, Jitter.y);

        // The jittered projection moves the image by the jitter, so a pixel samples the scene at its center minus the jitter.
        for (Uint32 y = 0; y < InputHeight; ++y)
        {
            for (Uint32 x = 0; x < InputWidth; ++x)
            {
                const float Value                     = PatternValue(x + 0.5f - Jitter.x - Offset.x, y + 0.5f - Jitter.y - Offset.y);
                ColorData[size_t{y} * InputWidth + x] = float4{Value, Value, Value, 1.f};
            }
        }
        UpdateTexture(pColor, ColorData.data(), sizeof(float4));

        ExecuteSuperResolutionAttribs Attribs;
        Attribs.pContext           = pContext;
        Attribs.pColorTextureSRV   = pColor->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        Attribs.pDepthTextureSRV   = pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        Attribs.pMotionVectorsSRV  = pMotion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        Attribs.pOutputTextureView = pOutput->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS);
        Attribs.JitterX            = Jitter.x * TestAttribs.JitterSign;
        Attribs.JitterY            = Jitter.y * TestAttribs.JitterSign;
        Attribs.MotionVectorScaleX = TestAttribs.MotionSign;
        Attribs.MotionVectorScaleY = TestAttribs.MotionSign;
        Attribs.CameraNear         = TestAttribs.ReverseZ ? 1000.f : 0.1f;
        Attribs.CameraFar          = TestAttribs.ReverseZ ? 0.1f : 1000.f;
        Attribs.CameraFovAngleVert = 1.0472f;
        Attribs.TimeDeltaInSeconds = 0.016f;
        Attribs.ResetHistory       = Frame == 0;
        ASSERT_TRUE(pUpscaler->Execute(Attribs));
        // The FFX runtime supports a limited number of frames in flight.
        pContext->WaitForIdle();
        pContext->FinishFrame();
    }

    CopyTextureAttribs CopyAttribs{pOutput, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, pStaging, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    pContext->CopyTexture(CopyAttribs);
    pContext->WaitForIdle();

    MappedTextureSubresource MappedData;
    pContext->MapTextureSubresource(pStaging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
    ASSERT_NE(MappedData.pData, nullptr);

    constexpr float ScaleX     = static_cast<float>(InputWidth) / OutputWidth;
    constexpr float ScaleY     = static_cast<float>(InputHeight) / OutputHeight;
    const float2    LastOffset = TestAttribs.Velocity * static_cast<float>(NumFrames - 1);

    double ErrorSum   = 0;
    Uint32 NumSamples = 0;
    // Skip the border: the moving pattern enters the screen there and has no history.
    for (Uint32 y = Border; y < OutputHeight - Border; ++y)
    {
        const auto* pRow = reinterpret_cast<const float4*>(static_cast<const Uint8*>(MappedData.pData) + y * MappedData.Stride);
        for (Uint32 x = Border; x < OutputWidth - Border; ++x)
        {
            const float Expected = PatternValue((x + 0.5f) * ScaleX - LastOffset.x, (y + 0.5f) * ScaleY - LastOffset.y);
            ErrorSum += std::abs(Expected - pRow[x].x);
            ++NumSamples;
        }
    }
    pContext->UnmapTextureSubresource(pStaging, 0, 0);
    MeanError = static_cast<float>(ErrorSum / NumSamples);
}

// Checks the jitter and motion vector conventions of the FSR backend: the output must be closer to
// the reference with the documented conventions than with any of them inverted.
// The depth is constant, so the reverse Z case only checks that such a context works, not how depth is interpreted.
TEST(SuperResolutionTest, FSRTemporalConventions)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());
    if (std::none_of(Variants.begin(), Variants.end(), [](const SuperResolutionInfo& Variant) { return Variant.VariantId == VariantId_FSRTemporal; }))
    {
        GTEST_SKIP() << "FSR temporal upscaling is not supported by this device";
    }

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    auto GetError = [&](const FSRPatternAttribs& Attribs) {
        float Error = -1.f;
        UpscaleFSRPattern(pFactory, Attribs, Error);
        return Error;
    };

    const float2 Velocity{0.75f, 0.375f};

    FSRPatternAttribs Static;
    FSRPatternAttribs StaticReverseZ    = Static;
    StaticReverseZ.ReverseZ             = true;
    FSRPatternAttribs StaticDepthBuffer = Static;
    StaticDepthBuffer.DepthBuffer       = true;
    FSRPatternAttribs WrongJitter       = Static;
    WrongJitter.JitterSign              = -1.f;
    FSRPatternAttribs Moving            = Static;
    Moving.Velocity                     = Velocity;
    FSRPatternAttribs WrongMotion       = Moving;
    WrongMotion.MotionSign              = -1.f;

    const float StaticError            = GetError(Static);
    const float StaticReverseZError    = GetError(StaticReverseZ);
    const float StaticDepthBufferError = GetError(StaticDepthBuffer);
    const float WrongJitterError       = GetError(WrongJitter);
    const float MovingError            = GetError(Moving);
    const float WrongMotionError       = GetError(WrongMotion);
    ASSERT_FALSE(HasFatalFailure());

    LOG_INFO_MESSAGE("FSR pattern errors: static ", StaticError, ", reverse Z ", StaticReverseZError, ", depth buffer ", StaticDepthBufferError, ", inverted jitter ", WrongJitterError,
                     ", moving ", MovingError, ", inverted motion ", WrongMotionError);

    EXPECT_GE(StaticError, 0.f);
    EXPECT_GE(MovingError, 0.f);
    EXPECT_LT(StaticError, WrongJitterError);
    EXPECT_LT(StaticReverseZError, WrongJitterError);
    EXPECT_LT(StaticDepthBufferError, WrongJitterError);
    EXPECT_LT(MovingError, WrongMotionError);
}

TEST(SuperResolutionTest, CreateRejectsInvalidOptimizationType)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    if (FindVariantByType(Variants.data(), NumVariants, SUPER_RESOLUTION_TYPE_TEMPORAL) == nullptr)
    {
        GTEST_SKIP() << "Temporal super resolution is not supported by this device";
    }

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    auto ExpectRejected = [&](const SuperResolutionDesc& Desc, const std::string& Case, const char* ValidationError) {
        // Expected substrings are matched from the back: the validation error comes first, then the factory's.
        TestingEnvironment::ErrorScope ExpectedErrors{"Failed to create super resolution upscaler", ValidationError};

        RefCntAutoPtr<ISuperResolution> pUpscaler;
        pFactory->CreateSuperResolution(Desc, &pUpscaler);
        EXPECT_EQ(pUpscaler, nullptr) << Case;
    };

    for (const SuperResolutionInfo& Variant : Variants)
    {
        if (Variant.Type != SUPER_RESOLUTION_TYPE_TEMPORAL)
            continue;

        SuperResolutionDesc ValidDesc;
        ValidDesc.Name             = "Test Invalid Optimization Type Upscaler";
        ValidDesc.VariantId        = Variant.VariantId;
        ValidDesc.OutputWidth      = 1920;
        ValidDesc.OutputHeight     = 1080;
        ValidDesc.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
        ValidDesc.InputWidth       = ValidDesc.OutputWidth;
        ValidDesc.InputHeight      = ValidDesc.OutputHeight;
        ValidDesc.ColorFormat      = TEX_FORMAT_RGBA16_FLOAT;
        ValidDesc.DepthFormat      = TEX_FORMAT_R32_FLOAT;
        ValidDesc.MotionFormat     = TEX_FORMAT_RG16_FLOAT;
        ValidDesc.Flags            = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
        ValidDesc.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED;

        const std::string VariantName = Variant.Name;

        SuperResolutionDesc InvalidType = ValidDesc;
        InvalidType.OptimizationType    = SUPER_RESOLUTION_OPTIMIZATION_TYPE_COUNT;
        ExpectRejected(InvalidType, VariantName + ": invalid optimization type", "Invalid optimization type");

        SuperResolutionDesc NativeWithSmallerInput = ValidDesc;
        NativeWithSmallerInput.OptimizationType    = SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE;
        NativeWithSmallerInput.InputWidth          = ValidDesc.OutputWidth / 2;
        NativeWithSmallerInput.InputHeight         = ValidDesc.OutputHeight / 2;

        SuperResolutionDesc NativeAtOutput = ValidDesc;
        NativeAtOutput.OptimizationType    = SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE;

        if ((Variant.TemporalCapFlags & SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE_RESOLUTION) != 0)
        {
            ExpectRejected(NativeWithSmallerInput, VariantName + ": native resolution with a smaller input", "Input resolution must equal output resolution");
        }
        else
        {
            ExpectRejected(NativeWithSmallerInput, VariantName + ": native resolution without support", "does not support native resolution");
            ExpectRejected(NativeAtOutput, VariantName + ": native resolution at the output without support", "does not support native resolution");
        }
    }
}

TEST(SuperResolution_CInterface, Factory)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);
    EXPECT_EQ(TestSuperResolutionFactoryCInterface(pFactory), 0);
}

TEST(SuperResolution_CInterface, SuperResolution)
{
    auto pFactory = GetFactory();
    ASSERT_NE(pFactory, nullptr);

    Uint32 NumVariants = 0;
    pFactory->EnumerateVariants(NumVariants, nullptr);
    if (NumVariants == 0)
    {
        GTEST_SKIP() << "No super resolution variants available on this device";
    }

    std::vector<SuperResolutionInfo> Variants(NumVariants);
    pFactory->EnumerateVariants(NumVariants, Variants.data());

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    SuperResolutionSourceSettingsAttribs QueryAttribs;
    QueryAttribs.VariantId        = Variants[0].VariantId;
    QueryAttribs.OutputWidth      = 1920;
    QueryAttribs.OutputHeight     = 1080;
    QueryAttribs.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED;
    QueryAttribs.OutputFormat     = TEX_FORMAT_RGBA16_FLOAT;
    if (Variants[0].Type == SUPER_RESOLUTION_TYPE_TEMPORAL)
        QueryAttribs.Flags = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;

    SuperResolutionSourceSettings SourceSettings;
    pFactory->GetSourceSettings(QueryAttribs, SourceSettings);

    SuperResolutionDesc Desc;
    Desc.Name         = "C Interface Test Upscaler";
    Desc.VariantId    = Variants[0].VariantId;
    Desc.OutputWidth  = QueryAttribs.OutputWidth;
    Desc.OutputHeight = QueryAttribs.OutputHeight;
    Desc.OutputFormat = QueryAttribs.OutputFormat;
    Desc.InputWidth   = SourceSettings.OptimalInputWidth;
    Desc.InputHeight  = SourceSettings.OptimalInputHeight;
    Desc.ColorFormat  = TEX_FORMAT_RGBA16_FLOAT;
    if (Variants[0].Type == SUPER_RESOLUTION_TYPE_TEMPORAL)
    {
        Desc.DepthFormat  = TEX_FORMAT_R32_FLOAT;
        Desc.MotionFormat = TEX_FORMAT_RG16_FLOAT;
        Desc.Flags        = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
    }

    RefCntAutoPtr<ISuperResolution> pUpscaler;
    pFactory->CreateSuperResolution(Desc, &pUpscaler);
    ASSERT_NE(pUpscaler, nullptr);

    EXPECT_EQ(TestSuperResolutionCInterface(pUpscaler), 0);
}

} // namespace
