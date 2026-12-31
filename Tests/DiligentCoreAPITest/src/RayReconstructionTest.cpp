/* Copyright 2026 Diligent Graphics LLC
 * Licensed under the Apache License, Version 2.0.
 */
#include "GPUTestingEnvironment.hpp"
#include "RayReconstructionFactoryLoader.h"
#include "gtest/gtest.h"
#include "BasicMath.hpp"
#include "Float16.hpp"
#include "GraphicsAccessories.hpp"
#include "LoadEngineDll.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#if SUPER_RESOLUTION_SUPPORTED
#    include "SuperResolutionFactoryLoader.h"
#endif
#if VULKAN_SUPPORTED
#    include "../../../Graphics/GraphicsEngineVulkan/include/VulkanTypeConversions.hpp"
#endif

using namespace Diligent;
using namespace Diligent::Testing;
extern "C" int TestRayReconstructionCInterface(IRayReconstruction*, IRayReconstructionFactory*);

TEST(RayReconstructionTest, InvalidSettingsDoNotReturnStaleResults)
{
    RefCntAutoPtr<IRayReconstructionFactory> Factory;
    LoadAndCreateRayReconstructionFactory(GPUTestingEnvironment::GetInstance()->GetDevice(), &Factory);
    ASSERT_NE(nullptr, Factory);
    RayReconstructionSourceSettingsAttribs Query;
    RayReconstructionSourceSettings        Settings;
    Settings.OptimalInputWidth  = 1280;
    Settings.OptimalInputHeight = 720;
    EXPECT_FALSE(Factory->GetSourceSettings(Query, Settings));
    EXPECT_EQ(0u, Settings.OptimalInputWidth);
    EXPECT_EQ(0u, Settings.OptimalInputHeight);
    Query.VariantId    = IID_Unknown;
    Query.OutputWidth  = 1280;
    Query.OutputHeight = 720;
    EXPECT_FALSE(Factory->GetSourceSettings(Query, Settings));
    RayReconstructionDesc Desc;
    Desc.InputWidth   = 1280;
    Desc.InputHeight  = 720;
    Desc.OutputWidth  = 640;
    Desc.OutputHeight = 360;
    RefCntAutoPtr<IRayReconstruction> RR;
    Factory->CreateRayReconstruction(Desc, &RR);
    EXPECT_EQ(nullptr, RR);
}

TEST(RayReconstructionTest, ProviderDispatchAndEnumerationBounds)
{
    auto*                                    Device = GPUTestingEnvironment::GetInstance()->GetDevice();
    RefCntAutoPtr<IRayReconstructionFactory> Factory;
    LoadAndCreateRayReconstructionFactory(Device, &Factory);
    ASSERT_NE(nullptr, Factory);
    Uint32 Available = 0;
    Factory->EnumerateVariants(Available, nullptr);
    // FSR is only an extension point; DLSS is the sole implemented provider.
    EXPECT_LE(Available, 1u);
    if (Device->GetDeviceInfo().Type == RENDER_DEVICE_TYPE_D3D11)
        EXPECT_EQ(0u, Available);
    RayReconstructionInfo Infos[2]{};
    Infos[0].VariantId = Infos[1].VariantId = IID_Unknown;
    Uint32 Count                            = 0;
    Factory->EnumerateVariants(Count, Infos);
    EXPECT_EQ(0u, Count);
    EXPECT_EQ(IID_Unknown, Infos[0].VariantId);
    Count = 2;
    Factory->EnumerateVariants(Count, Infos);
    EXPECT_EQ(Available, Count);
    EXPECT_EQ(IID_Unknown, Infos[1].VariantId);
    if (Available)
        EXPECT_EQ(RayReconstructionVariant_DLSS, Infos[0].VariantId);
    else
        EXPECT_EQ(IID_Unknown, Infos[0].VariantId);
    RayReconstructionDesc Desc;
    Desc.VariantId  = IID_Unknown;
    Desc.InputWidth = Desc.OutputWidth = 640;
    Desc.InputHeight = Desc.OutputHeight = 360;
    RefCntAutoPtr<IRayReconstruction> RR;
    Factory->CreateRayReconstruction(Desc, &RR);
    EXPECT_EQ(nullptr, RR);
    RayReconstructionSourceSettingsAttribs Query;
    Query.VariantId    = IID_Unknown;
    Query.OutputWidth  = 640;
    Query.OutputHeight = 360;
    RayReconstructionSourceSettings Settings;
    Settings.OptimalInputWidth = 640;
    EXPECT_FALSE(Factory->GetSourceSettings(Query, Settings));
    EXPECT_EQ(0u, Settings.OptimalInputWidth);
}

TEST(RayReconstructionTest, SharedAndStaticFactories)
{
    auto CreateShared = reinterpret_cast<CreateRayReconstructionFactoryType>(LoadEngineDll("RayReconstruction", "CreateRayReconstructionFactory"));
    ASSERT_NE(nullptr, CreateShared);
    auto*                                    Device = GPUTestingEnvironment::GetInstance()->GetDevice();
    RefCntAutoPtr<IRayReconstructionFactory> Shared, Static;
    CreateShared(Device, &Shared);
    LoadAndCreateRayReconstructionFactory(Device, &Static);
    ASSERT_NE(nullptr, Shared);
    ASSERT_NE(nullptr, Static);
    Uint32 SharedCount = 0, StaticCount = 0;
    Shared->EnumerateVariants(SharedCount, nullptr);
    Static->EnumerateVariants(StaticCount, nullptr);
    EXPECT_EQ(StaticCount, SharedCount);
    if (!StaticCount) GTEST_SKIP() << "NGX Ray Reconstruction unavailable";
    RayReconstructionSourceSettingsAttribs Query;
    Query.OutputWidth  = 1280;
    Query.OutputHeight = 720;
    RayReconstructionSourceSettings Settings;
    ASSERT_TRUE(Shared->GetSourceSettings(Query, Settings));
    Shared.Release();
    ASSERT_TRUE(Static->GetSourceSettings(Query, Settings));
    CreateShared(Device, &Shared);
    ASSERT_NE(nullptr, Shared);
    Static.Release();
    ASSERT_TRUE(Shared->GetSourceSettings(Query, Settings));
}

TEST(RayReconstructionTest, FactoryAndLifetime)
{
    auto*                                    Device = GPUTestingEnvironment::GetInstance()->GetDevice();
    RefCntAutoPtr<IRayReconstructionFactory> Factory;
    LoadAndCreateRayReconstructionFactory(Device, &Factory);
    ASSERT_NE(nullptr, Factory);
    Uint32 Count = 0;
    Factory->EnumerateVariants(Count, nullptr);
    if (!Count)
        GTEST_SKIP() << "NGX Ray Reconstruction unavailable";
    RayReconstructionInfo Info;
    Count = 1;
    Factory->EnumerateVariants(Count, &Info);
    ASSERT_EQ(1u, Count);
    EXPECT_EQ(RayReconstructionVariant_DLSS, Info.VariantId);

    RayReconstructionSourceSettingsAttribs Query;
    Query.OutputWidth  = 1280;
    Query.OutputHeight = 720;
    RayReconstructionSourceSettings Settings;
    ASSERT_TRUE(Factory->GetSourceSettings(Query, Settings));
    ASSERT_GT(Settings.OptimalInputWidth, 0u);
    EXPECT_LE(Settings.MinInputWidth, Settings.OptimalInputWidth);
    EXPECT_LE(Settings.OptimalInputWidth, Settings.MaxInputWidth);
    RayReconstructionDesc Desc;
    Desc.InputWidth   = Settings.OptimalInputWidth;
    Desc.InputHeight  = Settings.OptimalInputHeight;
    Desc.OutputWidth  = Query.OutputWidth;
    Desc.OutputHeight = Query.OutputHeight;
    RefCntAutoPtr<IRayReconstruction> RR;
    Factory->CreateRayReconstruction(Desc, &RR);
    ASSERT_NE(nullptr, RR);
    EXPECT_EQ(1, TestRayReconstructionCInterface(RR, Factory));
    Factory.Release();
    EXPECT_EQ(1280u, RR->GetDesc().OutputWidth);
    float X = 0, Y = 0;
    RR->GetJitterOffset(1, X, Y);
    EXPECT_GE(X, -0.5f);
    EXPECT_LE(X, 0.5f);
    EXPECT_GE(Y, -0.5f);
    EXPECT_LE(Y, 0.5f);
    RR.Release();
    LoadAndCreateRayReconstructionFactory(Device, &Factory);
    ASSERT_NE(nullptr, Factory);
    ASSERT_TRUE(Factory->GetSourceSettings(Query, Settings));
}

// NGX DLSS-RR (observed with nvngx_dlssd.dll 310.9.16) creates two internal images in the undefined layout when a
// feature is created, never transitions them from it, and its first barrier on them declares the general layout as
// the old one. The validation layer reports it on submit. Repro: https://github.com/hzqst/NvD3D12VkRRResourceTransition_BugRepro
static std::unique_ptr<TestingEnvironment::IgnoredErrorScope> IgnoreNGXLayoutError(IRenderDevice* Device)
{
    if (!Device->GetDeviceInfo().IsVulkanDevice())
        return nullptr;
    return std::make_unique<TestingEnvironment::IgnoredErrorScope>(std::vector<std::string>{
        "VUID-vkCmdDraw-None-09600",
        "[nv.ngx.dlssd.resource]",
        "to be in layout VK_IMAGE_LAYOUT_GENERAL--instead, current layout is VK_IMAGE_LAYOUT_UNDEFINED",
    });
}

TEST(RayReconstructionTest, EvaluateAndReadback)
{
    GPUTestingEnvironment::ScopedReset       Reset;
    auto*                                    Env     = GPUTestingEnvironment::GetInstance();
    auto*                                    Device  = Env->GetDevice();
    auto*                                    Context = Env->GetDeviceContext();
    RefCntAutoPtr<IRayReconstructionFactory> Factory;
    LoadAndCreateRayReconstructionFactory(Device, &Factory);
    ASSERT_NE(nullptr, Factory);
    Uint32 Count = 0;
    Factory->EnumerateVariants(Count, nullptr);
    if (!Count) GTEST_SKIP() << "NGX Ray Reconstruction unavailable";

    const auto IgnoredErrors = IgnoreNGXLayoutError(Device);

    // Exercise native and upscaled output, both roughness representations, and recreation.
    for (auto Quality : {RAY_RECONSTRUCTION_QUALITY_QUALITY, RAY_RECONSTRUCTION_QUALITY_NATIVE})
    {
        RayReconstructionSourceSettingsAttribs Query;
        Query.OutputWidth  = Quality == RAY_RECONSTRUCTION_QUALITY_NATIVE ? 640 : 1280;
        Query.OutputHeight = Quality == RAY_RECONSTRUCTION_QUALITY_NATIVE ? 360 : 720;
        Query.Quality      = Quality;
        RayReconstructionSourceSettings Settings;
        ASSERT_TRUE(Factory->GetSourceSettings(Query, Settings));
        RayReconstructionDesc Desc;
        Desc.InputWidth         = Settings.OptimalInputWidth;
        Desc.InputHeight        = Settings.OptimalInputHeight;
        Desc.OutputWidth        = Query.OutputWidth;
        Desc.OutputHeight       = Query.OutputHeight;
        Desc.Quality            = Quality;
        Desc.AutoExposure       = Quality != RAY_RECONSTRUCTION_QUALITY_NATIVE;
        char PresetOverride[16] = {};
        if (GetEnvironmentVariableA("DILIGENT_TEST_RR_PRESET", PresetOverride, sizeof(PresetOverride)) != 0)
            Desc.DLSSPreset = static_cast<RAY_RECONSTRUCTION_DLSS_PRESET>(std::strtoul(PresetOverride, nullptr, 10));
        Desc.RoughnessPacked = Quality == RAY_RECONSTRUCTION_QUALITY_NATIVE;
        RefCntAutoPtr<IRayReconstruction> RR, OtherRR;
        Factory->CreateRayReconstruction(Desc, &RR);
        auto CreateShared = reinterpret_cast<CreateRayReconstructionFactoryType>(LoadEngineDll("RayReconstruction", "CreateRayReconstructionFactory"));
        ASSERT_NE(nullptr, CreateShared);
        RefCntAutoPtr<IRayReconstructionFactory> SharedFactory;
        CreateShared(Device, &SharedFactory);
        ASSERT_NE(nullptr, SharedFactory);
        SharedFactory->CreateRayReconstruction(Desc, &OtherRR);
        SharedFactory.Release();
        ASSERT_NE(nullptr, RR);
        ASSERT_NE(nullptr, OtherRR);
        Factory.Release();

        const auto MakeTexture = [&](const char* Name, TEXTURE_FORMAT Format, Uint32 Components, const float* Value) {
            TextureDesc T;
            T.Name      = Name;
            T.Type      = RESOURCE_DIM_TEX_2D;
            T.Width     = Desc.InputWidth;
            T.Height    = Desc.InputHeight;
            T.Format    = Format;
            T.BindFlags = BIND_SHADER_RESOURCE;
            std::vector<float> Pixels(size_t{T.Width} * T.Height * Components);
            for (size_t i = 0; i < Pixels.size(); i += Components)
                std::copy(Value, Value + Components, Pixels.begin() + i);
            TextureSubResData Sub;
            Sub.pData  = Pixels.data();
            Sub.Stride = Uint64{T.Width} * Components * sizeof(float);
            TextureData             Data{&Sub, 1};
            RefCntAutoPtr<ITexture> Texture;
            Device->CreateTexture(T, &Data, &Texture);
            return Texture;
        };
        const float ColorValue[]     = {0.3f, 0.2f, 0.1f, 1};
        const float NormalValue[]    = {0, 0, -1, 0.5f};
        const float DepthValue[]     = {10};
        const float RoughnessValue[] = {0.5f};
        const float MotionValue[]    = {0, 0};
        auto        Color            = MakeTexture("RR radiance", TEX_FORMAT_RGBA32_FLOAT, 4, ColorValue);
        auto        Normal           = MakeTexture("RR normals", TEX_FORMAT_RGBA32_FLOAT, 4, NormalValue);
        auto        Depth            = MakeTexture("RR depth", TEX_FORMAT_R32_FLOAT, 1, DepthValue);
        auto        Roughness        = MakeTexture("RR roughness", TEX_FORMAT_R32_FLOAT, 1, RoughnessValue);
        auto        Motion           = MakeTexture("RR motion", TEX_FORMAT_RG32_FLOAT, 2, MotionValue);
        ASSERT_NE(nullptr, Color);
        ASSERT_NE(nullptr, Normal);
        ASSERT_NE(nullptr, Depth);
        ASSERT_NE(nullptr, Roughness);
        ASSERT_NE(nullptr, Motion);
        TextureDesc OutputDesc;
        OutputDesc.Name      = "RR output";
        OutputDesc.Type      = RESOURCE_DIM_TEX_2D;
        OutputDesc.Width     = Desc.OutputWidth;
        OutputDesc.Height    = Desc.OutputHeight;
        OutputDesc.Format    = TEX_FORMAT_RGBA16_FLOAT;
        OutputDesc.BindFlags = BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        RefCntAutoPtr<ITexture> Output;
        Device->CreateTexture(OutputDesc, nullptr, &Output);
        ASSERT_NE(nullptr, Output);
        ExecuteRayReconstructionAttribs A;
        A.pContext          = Context;
        A.pColorSRV         = Color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        A.pDiffuseAlbedoSRV = A.pSpecularAlbedoSRV = A.pColorSRV;
        A.pNormalsSRV                              = Normal->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        A.pDepthSRV                                = Depth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        A.pMotionVectorsSRV                        = Motion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        A.pRoughnessSRV                            = Desc.RoughnessPacked ? nullptr : Roughness->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        A.pOutputUAV                               = Output->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS);
        const auto Projection                      = float4x4::Projection(PI_F / 3, float(Desc.InputWidth) / Desc.InputHeight, 0.1f, 1000.0f, false);
        std::copy(&Projection.m00, &Projection.m00 + 16, A.ViewToClip);
        {
            auto Invalid      = A;
            Invalid.pColorSRV = nullptr;
            Env->SetErrorAllowance(1);
            EXPECT_FALSE(RR->Execute(Invalid));
            Env->SetErrorAllowance(0);
            Invalid            = A;
            Invalid.pOutputUAV = Output->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
            Env->SetErrorAllowance(1);
            EXPECT_FALSE(RR->Execute(Invalid));
            Env->SetErrorAllowance(0);
            Invalid          = A;
            Invalid.pContext = nullptr;
            Env->SetErrorAllowance(1);
            EXPECT_FALSE(RR->Execute(Invalid));
            Env->SetErrorAllowance(0);
            if (Env->GetNumDeferredContexts() != 0)
            {
                Invalid.pContext = Env->GetDeferredContext(0);
                Env->SetErrorAllowance(1);
                EXPECT_FALSE(RR->Execute(Invalid));
                Env->SetErrorAllowance(0);
            }
            for (Uint32 i = 0; i < Env->GetNumImmediateContexts(); ++i)
            {
                Invalid.pContext = Env->GetDeviceContext(i);
                if ((Invalid.pContext->GetDesc().QueueType & COMMAND_QUEUE_TYPE_GRAPHICS) == COMMAND_QUEUE_TYPE_GRAPHICS)
                    continue;
                TestingEnvironment::ErrorScope ExpectedErrors{"Invalid ray reconstruction execution attributes"};
                EXPECT_FALSE(RR->Execute(Invalid)) << Invalid.pContext->GetDesc().Name;
            }
            if (Device->GetDeviceInfo().Features.OcclusionQueries)
            {
                QueryDesc QDesc;
                QDesc.Name = "RR active query";
                QDesc.Type = QUERY_TYPE_OCCLUSION;
                RefCntAutoPtr<IQuery> ActiveQuery;
                Device->CreateQuery(QDesc, &ActiveQuery);
                ASSERT_NE(nullptr, ActiveQuery);
                Context->BeginQuery(ActiveQuery);
                {
                    TestingEnvironment::ErrorScope ExpectedErrors{"Invalid ray reconstruction execution attributes"};
                    EXPECT_FALSE(RR->Execute(A));
                }
                Context->EndQuery(ActiveQuery);
                // Do not release the query before the commands that use it are executed
                Context->WaitForIdle();
            }
        }
#if SUPER_RESOLUTION_SUPPORTED
        RefCntAutoPtr<ISuperResolutionFactory> SRFactory;
        SuperResolutionFactoryCreateInfo       SRFactoryCI;
        SRFactoryCI.pDevice = Device;
        LoadAndCreateSuperResolutionFactory(SRFactoryCI, &SRFactory);
        ASSERT_NE(nullptr, SRFactory);
        Uint32 SRCount = 0;
        SRFactory->EnumerateVariants(SRCount, nullptr);
        std::vector<SuperResolutionInfo> SRVariants(SRCount);
        SRFactory->EnumerateVariants(SRCount, SRVariants.data());
        RefCntAutoPtr<ISuperResolution> SR;
        for (const auto& Info : SRVariants)
        {
            if (std::string{Info.Name}.find("DLSS") == std::string::npos) continue;
            SuperResolutionDesc SD;
            SD.VariantId    = Info.VariantId;
            SD.InputWidth   = Desc.InputWidth;
            SD.InputHeight  = Desc.InputHeight;
            SD.OutputWidth  = Desc.OutputWidth;
            SD.OutputHeight = Desc.OutputHeight;
            SD.ColorFormat  = TEX_FORMAT_RGBA32_FLOAT;
            SD.DepthFormat  = TEX_FORMAT_R32_FLOAT;
            SD.MotionFormat = TEX_FORMAT_RG32_FLOAT;
            SD.OutputFormat = TEX_FORMAT_RGBA16_FLOAT;
            SD.Flags        = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
            SRFactory->CreateSuperResolution(SD, &SR);
            ASSERT_NE(nullptr, SR);
            break;
        }
        SRFactory.Release();
        if (SR)
        {
            ExecuteSuperResolutionAttribs SA;
            SA.pContext           = Context;
            SA.pColorTextureSRV   = A.pColorSRV;
            SA.pDepthTextureSRV   = A.pDepthSRV;
            SA.pMotionVectorsSRV  = A.pMotionVectorsSRV;
            SA.pOutputTextureView = A.pOutputUAV;
            SA.ResetHistory       = True;
            SR->Execute(SA);
            Context->Flush();
        }
#endif
        for (Uint32 Frame = 0; Frame < 4; ++Frame)
        {
            const float   Sentinel[] = {0, 0, 0, 0};
            ITextureView* RTV        = Output->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
            Context->SetRenderTargets(1, &RTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            Context->ClearRenderTarget(RTV, Sentinel, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            Context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
            Context->Flush(); // A dropped RR command buffer must leave a detectable zero output.
            // Leave a real barrier queued, as compute-produced RR guides do.
            StateTransitionDesc PendingBarrier{Output, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE};
            Context->TransitionResourceStates(1, &PendingBarrier);
            RR->GetJitterOffset(Frame, A.JitterX, A.JitterY);
            A.ResetHistory              = Frame == 2;
            A.pSpecularHitDistanceSRV   = Frame == 0 ? A.pDepthSRV : nullptr;
            A.pDiffuseHitDistanceSRV    = Frame == 0 ? A.pDepthSRV : nullptr;
            A.pSpecularMotionVectorsSRV = Frame == 1 ? A.pMotionVectorsSRV : nullptr;
            ASSERT_TRUE(RR->Execute(A));
            Context->Flush();
        }
        // The shared RR module must flush through the owning engine's virtual
        // context API, not an inline helper using another module's Vulkan loader.
        StateTransitionDesc PendingBarriers[] = {
            {Output, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_COPY_SOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
            {Output, RESOURCE_STATE_COPY_SOURCE, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE}};
        Context->TransitionResourceStates(2, PendingBarriers);
        ASSERT_TRUE(OtherRR->Execute(A));
        Context->Flush();
        OtherRR.Release();
#if SUPER_RESOLUTION_SUPPORTED
        SR.Release();
        ASSERT_TRUE(RR->Execute(A));
#endif

        OutputDesc.Name           = "RR readback";
        OutputDesc.BindFlags      = BIND_NONE;
        OutputDesc.Usage          = USAGE_STAGING;
        OutputDesc.CPUAccessFlags = CPU_ACCESS_READ;
        RefCntAutoPtr<ITexture> Readback;
        Device->CreateTexture(OutputDesc, nullptr, &Readback);
        ASSERT_NE(nullptr, Readback);
        CopyTextureAttribs Copy{Output, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, Readback, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
        Context->CopyTexture(Copy);
        Context->Flush();
        Context->WaitForIdle();
        MappedTextureSubresource Mapped;
        Context->MapTextureSubresource(Readback, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, Mapped);
        ASSERT_NE(nullptr, Mapped.pData);
        const auto* Pixel = reinterpret_cast<const Uint16*>(static_cast<const Uint8*>(Mapped.pData) + (Desc.OutputHeight / 2) * Mapped.Stride) + (Desc.OutputWidth / 2) * 4;
        for (Uint32 Channel = 0; Channel < 3; ++Channel)
        {
            EXPECT_NE(0x7c00u, Pixel[Channel] & 0x7c00u) << "Non-finite RR output";
            EXPECT_NE(0u, Pixel[Channel] & 0x7fffu) << "RR output was not written";
        }
        Context->UnmapTextureSubresource(Readback, 0, 0);
        RR.Release();
        LoadAndCreateRayReconstructionFactory(Device, &Factory);
        ASSERT_NE(nullptr, Factory);
    }
}

namespace
{
// Reconstructs a foreground square in front of a background, and returns the RGBA16F output.
// The depth is the same for all depth formats.
void ReconstructWithDepthFormat(IRayReconstructionFactory* Factory, TEXTURE_FORMAT DepthFormat, bool SwapDepth, std::vector<Uint16>& Pixels)
{
    auto* Env     = GPUTestingEnvironment::GetInstance();
    auto* Device  = Env->GetDevice();
    auto* Context = Env->GetDeviceContext();

    RayReconstructionSourceSettingsAttribs Query;
    Query.OutputWidth  = 1280;
    Query.OutputHeight = 720;
    Query.Quality      = RAY_RECONSTRUCTION_QUALITY_QUALITY;
    RayReconstructionSourceSettings Settings;
    ASSERT_TRUE(Factory->GetSourceSettings(Query, Settings));
    RayReconstructionDesc Desc;
    Desc.InputWidth   = Settings.OptimalInputWidth;
    Desc.InputHeight  = Settings.OptimalInputHeight;
    Desc.OutputWidth  = Query.OutputWidth;
    Desc.OutputHeight = Query.OutputHeight;
    Desc.Quality      = Query.Quality;
    Desc.AutoExposure = true;
    RefCntAutoPtr<IRayReconstruction> RR;
    Factory->CreateRayReconstruction(Desc, &RR);
    ASSERT_NE(nullptr, RR);

    const auto MakeTexture = [&](const char* Name, TEXTURE_FORMAT Format, Diligent::BIND_FLAGS BindFlags, Uint32 Components, const auto& GetValue) {
        TextureDesc T;
        T.Name      = Name;
        T.Type      = RESOURCE_DIM_TEX_2D;
        T.Width     = Desc.InputWidth;
        T.Height    = Desc.InputHeight;
        T.Format    = Format;
        T.BindFlags = BindFlags;
        std::vector<float> Data;
        Data.reserve(size_t{T.Width} * T.Height * Components);
        for (Uint32 y = 0; y < T.Height; ++y)
        {
            for (Uint32 x = 0; x < T.Width; ++x)
            {
                const bool   IsForeground = x > T.Width / 4 && x < T.Width / 2 && y > T.Height / 4 && y < T.Height / 2;
                const float4 Value        = GetValue(x, y, IsForeground);
                Data.insert(Data.end(), Value.Data(), Value.Data() + Components);
            }
        }
        TextureSubResData       Sub{Data.data(), Uint64{T.Width} * Components * sizeof(float)};
        TextureData             InitData{&Sub, 1};
        RefCntAutoPtr<ITexture> Texture;
        Device->CreateTexture(T, &InitData, &Texture);
        return Texture;
    };
    const Diligent::BIND_FLAGS DepthBind = DepthFormat == TEX_FORMAT_R32_FLOAT ? BIND_SHADER_RESOURCE : BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL;

    auto Color     = MakeTexture("RR radiance", TEX_FORMAT_RGBA32_FLOAT, BIND_SHADER_RESOURCE, 4, [](Uint32 x, Uint32 y, bool IsForeground) {
        const float Value = ((x * 7 + y * 13) % 11) / 10.f;
        return IsForeground ? float4{Value, 0.1f, 0.1f, 1.f} : float4{0.1f, Value, Value, 1.f};
    });
    auto Albedo    = MakeTexture("RR albedo", TEX_FORMAT_RGBA32_FLOAT, BIND_SHADER_RESOURCE, 4, [](Uint32, Uint32, bool) { return float4{0.5f, 0.5f, 0.5f, 1.f}; });
    auto Normal    = MakeTexture("RR normals", TEX_FORMAT_RGBA32_FLOAT, BIND_SHADER_RESOURCE, 4, [](Uint32, Uint32, bool) { return float4{0.f, 0.f, -1.f, 0.5f}; });
    auto Depth     = MakeTexture("RR depth", DepthFormat, DepthBind, 1, [SwapDepth](Uint32, Uint32, bool IsForeground) { return float4{IsForeground != SwapDepth ? 0.25f : 0.875f, 0.f, 0.f, 0.f}; });
    auto Roughness = MakeTexture("RR roughness", TEX_FORMAT_R32_FLOAT, BIND_SHADER_RESOURCE, 1, [](Uint32, Uint32, bool) { return float4{0.5f, 0.f, 0.f, 0.f}; });
    auto Motion    = MakeTexture("RR motion", TEX_FORMAT_RG32_FLOAT, BIND_SHADER_RESOURCE, 2, [](Uint32, Uint32, bool IsForeground) { return float4{IsForeground ? 2.f : -2.f, 0.f, 0.f, 0.f}; });
    ASSERT_TRUE(Color && Albedo && Normal && Depth && Roughness && Motion);

    TextureDesc OutputDesc;
    OutputDesc.Name      = "RR output";
    OutputDesc.Type      = RESOURCE_DIM_TEX_2D;
    OutputDesc.Width     = Desc.OutputWidth;
    OutputDesc.Height    = Desc.OutputHeight;
    OutputDesc.Format    = TEX_FORMAT_RGBA16_FLOAT;
    OutputDesc.BindFlags = BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE;
    RefCntAutoPtr<ITexture> Output, Readback;
    Device->CreateTexture(OutputDesc, nullptr, &Output);
    OutputDesc.Name           = "RR readback";
    OutputDesc.BindFlags      = BIND_NONE;
    OutputDesc.Usage          = USAGE_STAGING;
    OutputDesc.CPUAccessFlags = CPU_ACCESS_READ;
    Device->CreateTexture(OutputDesc, nullptr, &Readback);
    ASSERT_TRUE(Output && Readback);

    ExecuteRayReconstructionAttribs A;
    A.pContext            = Context;
    A.pColorSRV           = Color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    A.pDiffuseAlbedoSRV   = Albedo->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    A.pSpecularAlbedoSRV  = A.pDiffuseAlbedoSRV;
    A.pNormalsSRV         = Normal->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    A.pDepthSRV           = Depth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    A.pMotionVectorsSRV   = Motion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    A.pRoughnessSRV       = Roughness->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    A.pOutputUAV          = Output->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS);
    const auto Projection = float4x4::Projection(PI_F / 3, float(Desc.InputWidth) / Desc.InputHeight, 0.1f, 1000.0f, false);
    std::copy(&Projection.m00, &Projection.m00 + 16, A.ViewToClip);

    constexpr Uint32 NumFrames = 4;
    for (Uint32 Frame = 0; Frame < NumFrames; ++Frame)
    {
        RR->GetJitterOffset(Frame, A.JitterX, A.JitterY);
        A.ResetHistory = Frame == 0;
        ASSERT_TRUE(RR->Execute(A));
        Context->WaitForIdle();
        Context->FinishFrame();
    }

    CopyTextureAttribs Copy{Output, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, Readback, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    Context->CopyTexture(Copy);
    Context->WaitForIdle();
    MappedTextureSubresource Mapped;
    Context->MapTextureSubresource(Readback, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, Mapped);
    ASSERT_NE(nullptr, Mapped.pData);
    const size_t RowSize = size_t{Desc.OutputWidth} * 4;
    Pixels.resize(RowSize * Desc.OutputHeight);
    for (Uint32 y = 0; y < Desc.OutputHeight; ++y)
        std::memcpy(&Pixels[y * RowSize], static_cast<const Uint8*>(Mapped.pData) + y * Mapped.Stride, RowSize * sizeof(Uint16));
    Context->UnmapTextureSubresource(Readback, 0, 0);
}
} // namespace

#if VULKAN_SUPPORTED
// NGX gives the same result even if a depth texture is described with a wrong format and aspect, so check the description itself.
TEST(RayReconstructionTest, VkDepthViewDescription)
{
    struct TestCase
    {
        TEXTURE_FORMAT     TextureFormat;
        TEXTURE_FORMAT     ViewFormat;
        VkFormat           ExpectedFormat;
        VkImageAspectFlags ExpectedAspect;
    };
    const auto Check = [](const TestCase& Case, Diligent::BIND_FLAGS BindFlags) {
        TextureDesc Desc;
        Desc.Format     = Case.TextureFormat;
        Desc.BindFlags  = BindFlags;
        const auto Info = GetVkImageViewFormatInfo(Desc, Case.ViewFormat);
        EXPECT_EQ(Case.ExpectedFormat, Info.Format) << GetTextureFormatAttribs(Case.TextureFormat).Name;
        EXPECT_EQ(Case.ExpectedAspect, Info.AspectMask) << GetTextureFormatAttribs(Case.TextureFormat).Name;
    };

    const TestCase DepthCases[] = {
        {TEX_FORMAT_R32_TYPELESS, TEX_FORMAT_R32_FLOAT, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT},
        {TEX_FORMAT_D32_FLOAT, TEX_FORMAT_R32_FLOAT, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT},
        {TEX_FORMAT_D32_FLOAT, TEX_FORMAT_D32_FLOAT, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT},
        {TEX_FORMAT_R16_TYPELESS, TEX_FORMAT_R16_UNORM, VK_FORMAT_D16_UNORM, VK_IMAGE_ASPECT_DEPTH_BIT},
        {TEX_FORMAT_D16_UNORM, TEX_FORMAT_R16_UNORM, VK_FORMAT_D16_UNORM, VK_IMAGE_ASPECT_DEPTH_BIT},
        {TEX_FORMAT_R24G8_TYPELESS, TEX_FORMAT_R24_UNORM_X8_TYPELESS, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT},
        {TEX_FORMAT_D24_UNORM_S8_UINT, TEX_FORMAT_R24_UNORM_X8_TYPELESS, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT},
        {TEX_FORMAT_R32G8X24_TYPELESS, TEX_FORMAT_R32_FLOAT_X8X24_TYPELESS, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT},
    };
    for (const auto& Case : DepthCases)
        Check(Case, BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL);

    const TestCase ColorCases[] = {
        {TEX_FORMAT_R32_FLOAT, TEX_FORMAT_R32_FLOAT, VK_FORMAT_R32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT},
        {TEX_FORMAT_R32_TYPELESS, TEX_FORMAT_R32_FLOAT, VK_FORMAT_R32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT},
        {TEX_FORMAT_RGBA8_TYPELESS, TEX_FORMAT_RGBA8_UNORM_SRGB, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_ASPECT_COLOR_BIT},
    };
    for (const auto& Case : ColorCases)
        Check(Case, BIND_SHADER_RESOURCE);
}
#endif

// Checks that depth buffers, including typeless ones, give the same result as a color texture with the same depth.
TEST(RayReconstructionTest, DepthFormats)
{
    GPUTestingEnvironment::ScopedReset       Reset;
    auto*                                    Device = GPUTestingEnvironment::GetInstance()->GetDevice();
    RefCntAutoPtr<IRayReconstructionFactory> Factory;
    LoadAndCreateRayReconstructionFactory(Device, &Factory);
    ASSERT_NE(nullptr, Factory);
    Uint32 Count = 0;
    Factory->EnumerateVariants(Count, nullptr);
    if (!Count) GTEST_SKIP() << "NGX Ray Reconstruction unavailable";

    const auto IgnoredErrors = IgnoreNGXLayoutError(Device);

    std::vector<Uint16> Reference;
    ReconstructWithDepthFormat(Factory, TEX_FORMAT_R32_FLOAT, /*SwapDepth = */ false, Reference);
    ASSERT_FALSE(HasFatalFailure());

    constexpr float MaxDifference = 1e-4f;

    const auto GetMeanDifference = [&Reference](const std::vector<Uint16>& Output) {
        double Sum = 0;
        for (size_t i = 0; i < Output.size(); ++i)
            Sum += std::abs(Float16::HalfBitsToFloat(Output[i]) - Float16::HalfBitsToFloat(Reference[i]));
        return static_cast<float>(Sum / Output.size());
    };

    {
        // Make sure that the output depends on the depth
        std::vector<Uint16> SwappedDepth;
        ReconstructWithDepthFormat(Factory, TEX_FORMAT_R32_FLOAT, /*SwapDepth = */ true, SwappedDepth);
        ASSERT_FALSE(HasFatalFailure());
        const float Difference = GetMeanDifference(SwappedDepth);
        LOG_INFO_MESSAGE("Ray reconstruction, TEX_FORMAT_R32_FLOAT swapped: mean difference ", Difference);
        EXPECT_GT(Difference, MaxDifference * 2.f);
    }

    for (TEXTURE_FORMAT DepthFormat : {TEX_FORMAT_D32_FLOAT, TEX_FORMAT_R32_TYPELESS})
    {
        const char* FormatName = GetTextureFormatAttribs(DepthFormat).Name;
        SCOPED_TRACE(FormatName);

        std::vector<Uint16> Output;
        ReconstructWithDepthFormat(Factory, DepthFormat, /*SwapDepth = */ false, Output);
        ASSERT_FALSE(HasFatalFailure());

        const float Difference = GetMeanDifference(Output);
        LOG_INFO_MESSAGE("Ray reconstruction, ", FormatName, ": mean difference ", Difference);
        EXPECT_LE(Difference, MaxDifference);
    }
}

namespace
{
constexpr char      kInvalidExecuteMessage[] = "Invalid ray reconstruction execution attributes";
std::atomic<Uint32> SharedModuleExecuteErrors{0};

void DILIGENT_CALL_TYPE CountSharedModuleExecuteErrors(DEBUG_MESSAGE_SEVERITY Severity, const Char* Message, const Char*, const Char*, int)
{
    if (Severity == DEBUG_MESSAGE_SEVERITY_ERROR && Message != nullptr && std::strstr(Message, kInvalidExecuteMessage) != nullptr)
        ++SharedModuleExecuteErrors;
}
} // namespace

// Every module has its own debug output: the shared module reports to the
// application only through the callback set on its factory.
TEST(RayReconstructionTest, SharedFactoryMessageCallback)
{
    auto CreateShared = reinterpret_cast<CreateRayReconstructionFactoryType>(LoadEngineDll("RayReconstruction", "CreateRayReconstructionFactory"));
    ASSERT_NE(nullptr, CreateShared);
    auto*                                    Device = GPUTestingEnvironment::GetInstance()->GetDevice();
    RefCntAutoPtr<IRayReconstructionFactory> Factory;
    CreateShared(Device, &Factory);
    ASSERT_NE(nullptr, Factory);
    Uint32 Count = 0;
    Factory->EnumerateVariants(Count, nullptr);
    if (!Count)
        GTEST_SKIP() << "NGX Ray Reconstruction unavailable";
    RayReconstructionSourceSettingsAttribs Query;
    Query.OutputWidth  = 640;
    Query.OutputHeight = 360;
    RayReconstructionSourceSettings Settings;
    ASSERT_TRUE(Factory->GetSourceSettings(Query, Settings));
    RayReconstructionDesc Desc;
    Desc.InputWidth   = Settings.OptimalInputWidth;
    Desc.InputHeight  = Settings.OptimalInputHeight;
    Desc.OutputWidth  = Query.OutputWidth;
    Desc.OutputHeight = Query.OutputHeight;
    RefCntAutoPtr<IRayReconstruction> RR;
    Factory->CreateRayReconstruction(Desc, &RR);
    ASSERT_NE(nullptr, RR);

    Factory->SetBreakOnError(false);
    Factory->SetMessageCallback(CountSharedModuleExecuteErrors);
    SharedModuleExecuteErrors = 0;
    EXPECT_FALSE(RR->Execute(ExecuteRayReconstructionAttribs{}));
    EXPECT_EQ(1u, SharedModuleExecuteErrors.load());
    // Later shared-module errors go to the testing environment, which fails unexpected ones.
    Factory->SetMessageCallback(DebugMessageCallback);
}
