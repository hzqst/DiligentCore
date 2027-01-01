/*
 *  Copyright 2019-2022 Diligent Graphics LLC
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

#include <array>
#include <cstring>
#include <vector>

#include "GPUTestingEnvironment.hpp"
#include "TestingSwapChainBase.hpp"

#include "gtest/gtest.h"

#include "InlineShaders/VariableShadingRateTestHLSL.h"
#include "VariableShadingRateTestConstants.hpp"

namespace Diligent
{

namespace Testing
{

#if D3D12_SUPPORTED
void VariableShadingRatePerDrawTestReferenceD3D12(ISwapChain* pSwapChain);
void VariableShadingRatePerPrimitiveTestReferenceD3D12(ISwapChain* pSwapChain);
void VariableShadingRateTextureBasedTestReferenceD3D12(ISwapChain* pSwapChain);
#endif

#if VULKAN_SUPPORTED
void VariableShadingRatePerDrawTestReferenceVk(ISwapChain* pSwapChain);
void VariableShadingRatePerPrimitiveTestReferenceVk(ISwapChain* pSwapChain);
void VariableShadingRateTextureBasedTestReferenceVk(ISwapChain* pSwapChain);
#endif

RefCntAutoPtr<ITextureView> CreateShadingRateTexture(IRenderDevice* pDevice, ISwapChain* pSwapChain, Uint32 SampleCount = 1, Uint32 ArraySize = 1)
{
    const auto& SCDesc  = pSwapChain->GetDesc();
    const auto& SRProps = pDevice->GetAdapterInfo().ShadingRate;

    SHADING_RATE RemapShadingRate[SHADING_RATE_MAX + 1] = {};

    for (Uint32 i = 0; i < _countof(RemapShadingRate); ++i)
    {
        // ShadingRates is sorted from largest to lower rate.
        for (Uint32 j = 0; j < SRProps.NumShadingRates; ++j)
        {
            if (static_cast<SHADING_RATE>(i) >= SRProps.ShadingRates[j].Rate && SRProps.ShadingRates[j].HasSampleCount(SampleCount))
            {
                RemapShadingRate[i] = SRProps.ShadingRates[j].Rate;
                break;
            }
        }
    }

    TextureDesc TexDesc;
    TexDesc.Name        = "Shading rate texture";
    TexDesc.Type        = ArraySize > 1 ? RESOURCE_DIM_TEX_2D_ARRAY : RESOURCE_DIM_TEX_2D;
    TexDesc.Width       = SCDesc.Width / SRProps.MaxTileSize[0];
    TexDesc.Height      = SCDesc.Height / SRProps.MaxTileSize[1];
    TexDesc.ArraySize   = ArraySize;
    TexDesc.Format      = TEX_FORMAT_R8_UINT;
    TexDesc.BindFlags   = BIND_SHADING_RATE;
    TexDesc.Usage       = USAGE_IMMUTABLE;
    TexDesc.SampleCount = 1;

    std::vector<Uint8> SRData;
    SRData.resize(TexDesc.Width * TexDesc.Height * ArraySize);
    for (Uint32 a = 0; a < ArraySize; ++a)
    {
        for (Uint32 y = 0; y < TexDesc.Height; ++y)
        {
            for (Uint32 x = 0; x < TexDesc.Width; ++x)
            {
                auto SR  = VRSTestingConstants::TextureBased::GenTexture(x, y, TexDesc.Width, TexDesc.Height);
                auto Idx = x + y * TexDesc.Width + a * TexDesc.Width * TexDesc.Height;

                SRData[Idx] = RemapShadingRate[SR];
            }
        }
    }

    std::vector<TextureSubResData> SubResData(ArraySize);
    for (Uint32 a = 0; a < ArraySize; ++a)
    {
        SubResData[a].pData  = SRData.data() + (a * TexDesc.Width * TexDesc.Height);
        SubResData[a].Stride = TexDesc.Width;
    }

    TextureData TexData;
    TexData.pSubResources   = SubResData.data();
    TexData.NumSubresources = ArraySize;

    RefCntAutoPtr<ITexture> pSRTex;
    pDevice->CreateTexture(TexDesc, &TexData, &pSRTex);
    if (pSRTex == nullptr)
        return {};

    auto* pSRView = pSRTex->GetDefaultView(TEXTURE_VIEW_SHADING_RATE);
    if (pSRView == nullptr)
        return {};

    return RefCntAutoPtr<ITextureView>{pSRView};
}

} // namespace Testing

} // namespace Diligent

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

TEST(VariableShadingRateTest, ValidateSupportedShadingRates)
{
    auto* pEnv    = GPUTestingEnvironment::GetInstance();
    auto* pDevice = pEnv->GetDevice();
    if (!pDevice->GetDeviceInfo().Features.VariableRateShading)
    {
        GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    const auto& SRProps = pDevice->GetAdapterInfo().ShadingRate;

    for (Uint32 i = 1; i < SRProps.NumShadingRates; ++i)
    {
        const auto& Prev = SRProps.ShadingRates[i - 1];
        const auto& Curr = SRProps.ShadingRates[i];

        ASSERT_GT(Prev.Rate, Curr.Rate);
    }
}


TEST(VariableShadingRateTest, PerDraw)
{
    auto* pEnv    = GPUTestingEnvironment::GetInstance();
    auto* pDevice = pEnv->GetDevice();
    if (!pDevice->GetDeviceInfo().Features.VariableRateShading)
    {
        GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    const auto& SRProps = pDevice->GetAdapterInfo().ShadingRate;
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_PER_DRAW))
    {
        GTEST_SKIP() << "Per draw shading rate is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_SHADING_RATE_SHADER_INPUT))
    {
        GTEST_SKIP() << "SV_ShadingRate pixel shader input is not supported by this device";
    }

    auto* pSwapChain = pEnv->GetSwapChain();
    auto* pContext   = pEnv->GetDeviceContext();

    RefCntAutoPtr<ITestingSwapChain> pTestingSwapChain(pSwapChain, IID_TestingSwapChain);
    if (pTestingSwapChain)
    {
        pContext->Flush();
        pContext->InvalidateState();

        auto deviceType = pDevice->GetDeviceInfo().Type;
        switch (deviceType)
        {
#if D3D12_SUPPORTED
            case RENDER_DEVICE_TYPE_D3D12:
                VariableShadingRatePerDrawTestReferenceD3D12(pSwapChain);
                break;
#endif

#if VULKAN_SUPPORTED
            case RENDER_DEVICE_TYPE_VULKAN:
                VariableShadingRatePerDrawTestReferenceVk(pSwapChain);
                break;
#endif

            case RENDER_DEVICE_TYPE_UNDEFINED: // to avoid empty switch
            default:
                LOG_ERROR_AND_THROW("Unsupported device type");
        }

        pTestingSwapChain->TakeSnapshot();
    }
    GPUTestingEnvironment::ScopedReleaseResources EnvironmentAutoReset;

    GraphicsPipelineStateCreateInfo PSOCreateInfo;

    auto& PSODesc          = PSOCreateInfo.PSODesc;
    auto& GraphicsPipeline = PSOCreateInfo.GraphicsPipeline;

    PSODesc.Name = "Per pipeline shading test";

    GraphicsPipeline.NumRenderTargets                     = 1;
    GraphicsPipeline.RTVFormats[0]                        = pSwapChain->GetDesc().ColorBufferFormat;
    GraphicsPipeline.PrimitiveTopology                    = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    GraphicsPipeline.RasterizerDesc.CullMode              = CULL_MODE_BACK;
    GraphicsPipeline.RasterizerDesc.FillMode              = FILL_MODE_SOLID;
    GraphicsPipeline.RasterizerDesc.FrontCounterClockwise = False;

    GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    GraphicsPipeline.ShadingRateFlags             = PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE;

    ShaderCreateInfo ShaderCI;
    ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
    ShaderCI.ShaderCompiler = SHADER_COMPILER_DXC;

    RefCntAutoPtr<IShader> pVS;
    {
        ShaderCI.Desc.ShaderType = SHADER_TYPE_VERTEX;
        ShaderCI.EntryPoint      = "main";
        ShaderCI.Desc.Name       = "Per pipeline shading test - VS";
        ShaderCI.Source          = HLSL::PerDrawShadingRate_VS.c_str();

        pDevice->CreateShader(ShaderCI, &pVS);
        ASSERT_NE(pVS, nullptr);
    }

    RefCntAutoPtr<IShader> pPS;
    {
        ShaderCI.Desc.ShaderType = SHADER_TYPE_PIXEL;
        ShaderCI.EntryPoint      = "main";
        ShaderCI.Desc.Name       = "Per pipeline shading test - PS";
        ShaderCI.Source          = HLSL::PerDrawShadingRate_PS.c_str();

        pDevice->CreateShader(ShaderCI, &pPS);
        ASSERT_NE(pPS, nullptr);
    }

    PSOCreateInfo.pVS = pVS;
    PSOCreateInfo.pPS = pPS;
    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
    ASSERT_NE(pPSO, nullptr);

    ITextureView* pRTVs[] = {pSwapChain->GetCurrentBackBufferRTV()};
    pContext->SetRenderTargets(1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    const float ClearColor[] = {0.f, 0.f, 0.f, 0.f};
    pContext->ClearRenderTarget(pRTVs[0], ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    pContext->SetPipelineState(pPSO);

    pContext->SetShadingRate(SHADING_RATE_2X2, SHADING_RATE_COMBINER_PASSTHROUGH, SHADING_RATE_COMBINER_PASSTHROUGH);

    DrawAttribs drawAttrs{3, DRAW_FLAG_VERIFY_ALL};
    pContext->Draw(drawAttrs);

    pSwapChain->Present();
}


TEST(VariableShadingRateTest, PerPrimitive)
{
    auto* pEnv    = GPUTestingEnvironment::GetInstance();
    auto* pDevice = pEnv->GetDevice();
    if (!pDevice->GetDeviceInfo().Features.VariableRateShading)
    {
        GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    const auto& SRProps = pDevice->GetAdapterInfo().ShadingRate;
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_PER_PRIMITIVE))
    {
        GTEST_SKIP() << "Per primitive shading rate is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_SHADING_RATE_SHADER_INPUT))
    {
        GTEST_SKIP() << "SV_ShadingRate pixel shader input is not supported by this device";
    }

    auto* pSwapChain = pEnv->GetSwapChain();
    auto* pContext   = pEnv->GetDeviceContext();

    RefCntAutoPtr<ITestingSwapChain> pTestingSwapChain(pSwapChain, IID_TestingSwapChain);
    if (pTestingSwapChain)
    {
        pContext->Flush();
        pContext->InvalidateState();

        auto deviceType = pDevice->GetDeviceInfo().Type;
        switch (deviceType)
        {
#if D3D12_SUPPORTED
            case RENDER_DEVICE_TYPE_D3D12:
                VariableShadingRatePerPrimitiveTestReferenceD3D12(pSwapChain);
                break;
#endif

#if VULKAN_SUPPORTED
            case RENDER_DEVICE_TYPE_VULKAN:
                VariableShadingRatePerPrimitiveTestReferenceVk(pSwapChain);
                break;
#endif

            case RENDER_DEVICE_TYPE_UNDEFINED: // to avoid empty switch
            default:
                LOG_ERROR_AND_THROW("Unsupported device type");
        }

        pTestingSwapChain->TakeSnapshot();
    }
    GPUTestingEnvironment::ScopedReleaseResources EnvironmentAutoReset;

    GraphicsPipelineStateCreateInfo PSOCreateInfo;

    auto& PSODesc          = PSOCreateInfo.PSODesc;
    auto& GraphicsPipeline = PSOCreateInfo.GraphicsPipeline;

    PSODesc.Name = "Per primitive shading test";

    GraphicsPipeline.NumRenderTargets                     = 1;
    GraphicsPipeline.RTVFormats[0]                        = pSwapChain->GetDesc().ColorBufferFormat;
    GraphicsPipeline.PrimitiveTopology                    = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    GraphicsPipeline.RasterizerDesc.CullMode              = CULL_MODE_BACK;
    GraphicsPipeline.RasterizerDesc.FillMode              = FILL_MODE_SOLID;
    GraphicsPipeline.RasterizerDesc.FrontCounterClockwise = False;

    GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    GraphicsPipeline.ShadingRateFlags             = PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE;

    const LayoutElement Elements[] = {
        {0, 0, 2, VT_FLOAT32, False, offsetof(PosAndRate, Pos)},
        {1, 0, 1, VT_UINT32, False, offsetof(PosAndRate, Rate)} //
    };
    GraphicsPipeline.InputLayout.NumElements    = _countof(Elements);
    GraphicsPipeline.InputLayout.LayoutElements = Elements;

    ShaderCreateInfo ShaderCI;
    ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
    ShaderCI.ShaderCompiler = SHADER_COMPILER_DXC;

    RefCntAutoPtr<IShader> pVS;
    {
        ShaderCI.Desc.ShaderType = SHADER_TYPE_VERTEX;
        ShaderCI.EntryPoint      = "main";
        ShaderCI.Desc.Name       = "Per primitive shading test - VS";
        ShaderCI.Source          = HLSL::PerPrimitiveShadingRate_VS.c_str();

        pDevice->CreateShader(ShaderCI, &pVS);
        ASSERT_NE(pVS, nullptr);
    }

    RefCntAutoPtr<IShader> pPS;
    {
        ShaderCI.Desc.ShaderType = SHADER_TYPE_PIXEL;
        ShaderCI.EntryPoint      = "main";
        ShaderCI.Desc.Name       = "Per primitive shading test - PS";
        ShaderCI.Source          = HLSL::PerPrimitiveShadingRate_PS.c_str();

        pDevice->CreateShader(ShaderCI, &pPS);
        ASSERT_NE(pPS, nullptr);
    }

    PSOCreateInfo.pVS = pVS;
    PSOCreateInfo.pPS = pPS;
    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
    ASSERT_NE(pPSO, nullptr);

    const auto& Verts = VRSTestingConstants::PerPrimitive::Vertices;

    BufferData BuffData{Verts, sizeof(Verts)};
    BufferDesc BuffDesc;
    BuffDesc.Name      = "Vertex buffer";
    BuffDesc.Size      = BuffData.DataSize;
    BuffDesc.BindFlags = BIND_VERTEX_BUFFER;
    BuffDesc.Usage     = USAGE_IMMUTABLE;

    RefCntAutoPtr<IBuffer> pVB;
    pDevice->CreateBuffer(BuffDesc, &BuffData, &pVB);
    ASSERT_NE(pVB, nullptr);

    ITextureView* pRTVs[] = {pSwapChain->GetCurrentBackBufferRTV()};
    pContext->SetRenderTargets(1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    const float ClearColor[] = {0.f, 0.f, 0.f, 0.f};
    pContext->ClearRenderTarget(pRTVs[0], ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    // Use shading rate from vertex shader
    pContext->SetShadingRate(SHADING_RATE_1X1, SHADING_RATE_COMBINER_OVERRIDE, SHADING_RATE_COMBINER_PASSTHROUGH);

    pContext->SetPipelineState(pPSO);

    IBuffer* VBuffers[] = {pVB};
    pContext->SetVertexBuffers(0, 1, VBuffers, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, SET_VERTEX_BUFFERS_FLAG_RESET);

    DrawAttribs drawAttrs{_countof(Verts), DRAW_FLAG_VERIFY_ALL};
    pContext->Draw(drawAttrs);

    pSwapChain->Present();
}


TEST(VariableShadingRateTest, TextureBased)
{
    auto* pEnv    = GPUTestingEnvironment::GetInstance();
    auto* pDevice = pEnv->GetDevice();
    if (!pDevice->GetDeviceInfo().Features.VariableRateShading)
    {
        GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    const auto& SRProps = pDevice->GetAdapterInfo().ShadingRate;
    if (SRProps.Format != SHADING_RATE_FORMAT_PALETTE)
    {
        GTEST_SKIP() << "Palette shading rate format is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_TEXTURE_BASED))
    {
        GTEST_SKIP() << "Shading rate texture is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_SHADING_RATE_SHADER_INPUT))
    {
        GTEST_SKIP() << "SV_ShadingRate pixel shader input is not supported by this device";
    }

    auto* pSwapChain = pEnv->GetSwapChain();
    auto* pContext   = pEnv->GetDeviceContext();

    RefCntAutoPtr<ITestingSwapChain> pTestingSwapChain(pSwapChain, IID_TestingSwapChain);
    if (pTestingSwapChain)
    {
        pContext->Flush();
        pContext->InvalidateState();

        auto deviceType = pDevice->GetDeviceInfo().Type;
        switch (deviceType)
        {
#if D3D12_SUPPORTED
            case RENDER_DEVICE_TYPE_D3D12:
                VariableShadingRateTextureBasedTestReferenceD3D12(pSwapChain);
                break;
#endif

#if VULKAN_SUPPORTED
            case RENDER_DEVICE_TYPE_VULKAN:
                VariableShadingRateTextureBasedTestReferenceVk(pSwapChain);
                break;
#endif

            case RENDER_DEVICE_TYPE_UNDEFINED: // to avoid empty switch
            default:
                LOG_ERROR_AND_THROW("Unsupported device type");
        }

        pTestingSwapChain->TakeSnapshot();
    }
    GPUTestingEnvironment::ScopedReleaseResources EnvironmentAutoReset;

    const auto& SCDesc = pSwapChain->GetDesc();

    GraphicsPipelineStateCreateInfo PSOCreateInfo;

    auto& PSODesc          = PSOCreateInfo.PSODesc;
    auto& GraphicsPipeline = PSOCreateInfo.GraphicsPipeline;

    PSODesc.Name = "Texture based shading test";

    GraphicsPipeline.NumRenderTargets                     = 1;
    GraphicsPipeline.RTVFormats[0]                        = SCDesc.ColorBufferFormat;
    GraphicsPipeline.PrimitiveTopology                    = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    GraphicsPipeline.RasterizerDesc.CullMode              = CULL_MODE_BACK;
    GraphicsPipeline.RasterizerDesc.FillMode              = FILL_MODE_SOLID;
    GraphicsPipeline.RasterizerDesc.FrontCounterClockwise = False;

    GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    GraphicsPipeline.ShadingRateFlags             = PIPELINE_SHADING_RATE_FLAG_TEXTURE_BASED;

    ShaderCreateInfo ShaderCI;
    ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
    ShaderCI.ShaderCompiler = SHADER_COMPILER_DXC;

    RefCntAutoPtr<IShader> pVS;
    {
        ShaderCI.Desc.ShaderType = SHADER_TYPE_VERTEX;
        ShaderCI.EntryPoint      = "main";
        ShaderCI.Desc.Name       = "Texture based shading test - VS";
        ShaderCI.Source          = HLSL::TextureBasedShadingRate_VS.c_str();

        pDevice->CreateShader(ShaderCI, &pVS);
        ASSERT_NE(pVS, nullptr);
    }

    RefCntAutoPtr<IShader> pPS;
    {
        ShaderCI.Desc.ShaderType = SHADER_TYPE_PIXEL;
        ShaderCI.EntryPoint      = "main";
        ShaderCI.Desc.Name       = "Texture based shading test - PS";
        ShaderCI.Source          = HLSL::TextureBasedShadingRate_PS.c_str();

        pDevice->CreateShader(ShaderCI, &pPS);
        ASSERT_NE(pPS, nullptr);
    }

    PSOCreateInfo.pVS = pVS;
    PSOCreateInfo.pPS = pPS;
    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
    ASSERT_NE(pPSO, nullptr);

    auto pSRView = CreateShadingRateTexture(pDevice, pSwapChain);
    ASSERT_NE(pSRView, nullptr);

    ITextureView*           pRTVs[] = {pSwapChain->GetCurrentBackBufferRTV()};
    SetRenderTargetsAttribs RTAttrs;
    RTAttrs.NumRenderTargets    = 1;
    RTAttrs.ppRenderTargets     = pRTVs;
    RTAttrs.pShadingRateMap     = pSRView;
    RTAttrs.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    pContext->SetRenderTargetsExt(RTAttrs);

    const float ClearColor[] = {0.f, 0.f, 0.f, 0.f};
    pContext->ClearRenderTarget(pRTVs[0], ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    pContext->SetShadingRate(SHADING_RATE_1X1, SHADING_RATE_COMBINER_PASSTHROUGH, SHADING_RATE_COMBINER_OVERRIDE);

    pContext->SetPipelineState(pPSO);

    DrawAttribs drawAttrs{3, DRAW_FLAG_VERIFY_ALL};
    pContext->Draw(drawAttrs);

    pSwapChain->Present();
}


TEST(VariableShadingRateTest, TextureBasedWithTextureArray)
{
    auto*       pEnv     = GPUTestingEnvironment::GetInstance();
    auto*       pDevice  = pEnv->GetDevice();
    const auto& Features = pDevice->GetDeviceInfo().Features;
    if (!Features.VariableRateShading)
    {
        GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    const auto& SRProps = pDevice->GetAdapterInfo().ShadingRate;
    if (SRProps.Format != SHADING_RATE_FORMAT_PALETTE)
    {
        GTEST_SKIP() << "Palette shading rate format is not supported by this device";
    }
    if ((SRProps.CapFlags & SHADING_RATE_CAP_FLAG_TEXTURE_BASED) == 0 || (SRProps.CapFlags & SHADING_RATE_CAP_FLAG_TEXTURE_ARRAY) == 0)
    {
        GTEST_SKIP() << "Shading rate texture array is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_SHADING_RATE_SHADER_INPUT))
    {
        GTEST_SKIP() << "SV_ShadingRate pixel shader input is not supported by this device";
    }

    auto* pSwapChain = pEnv->GetSwapChain();
    auto* pContext   = pEnv->GetDeviceContext();

    RefCntAutoPtr<ITestingSwapChain> pTestingSwapChain(pSwapChain, IID_TestingSwapChain);
    if (pTestingSwapChain)
    {
        pContext->Flush();
        pContext->InvalidateState();

        auto deviceType = pDevice->GetDeviceInfo().Type;
        switch (deviceType)
        {
#if D3D12_SUPPORTED
            case RENDER_DEVICE_TYPE_D3D12:
                VariableShadingRateTextureBasedTestReferenceD3D12(pSwapChain);
                break;
#endif

#if VULKAN_SUPPORTED
            case RENDER_DEVICE_TYPE_VULKAN:
                VariableShadingRateTextureBasedTestReferenceVk(pSwapChain);
                break;
#endif

            case RENDER_DEVICE_TYPE_UNDEFINED: // to avoid empty switch
            default:
                LOG_ERROR_AND_THROW("Unsupported device type");
        }

        pTestingSwapChain->TakeSnapshot();
    }
    GPUTestingEnvironment::ScopedReleaseResources EnvironmentAutoReset;

    const auto&  SCDesc    = pSwapChain->GetDesc();
    const Uint32 ArraySize = 2;

    RefCntAutoPtr<IPipelineState> pPSO;
    {
        GraphicsPipelineStateCreateInfo PSOCreateInfo;

        auto& PSODesc          = PSOCreateInfo.PSODesc;
        auto& GraphicsPipeline = PSOCreateInfo.GraphicsPipeline;

        PSODesc.Name = "Texture based shading test";

        GraphicsPipeline.NumRenderTargets                     = 1;
        GraphicsPipeline.RTVFormats[0]                        = SCDesc.ColorBufferFormat;
        GraphicsPipeline.PrimitiveTopology                    = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        GraphicsPipeline.RasterizerDesc.CullMode              = CULL_MODE_BACK;
        GraphicsPipeline.RasterizerDesc.FillMode              = FILL_MODE_SOLID;
        GraphicsPipeline.RasterizerDesc.FrontCounterClockwise = False;

        GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
        GraphicsPipeline.ShadingRateFlags             = PIPELINE_SHADING_RATE_FLAG_TEXTURE_BASED;

        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.ShaderCompiler = SHADER_COMPILER_DXC;

        RefCntAutoPtr<IShader> pVS;
        {
            ShaderCI.Desc.ShaderType = SHADER_TYPE_VERTEX;
            ShaderCI.EntryPoint      = "main";
            ShaderCI.Desc.Name       = "Texture based shading test - VS";
            ShaderCI.Source          = HLSL::TextureBasedShadingRateWithTextureArray_VS.c_str();

            pDevice->CreateShader(ShaderCI, &pVS);
            ASSERT_NE(pVS, nullptr);
        }

        RefCntAutoPtr<IShader> pGS;
        {
            ShaderCI.Desc.ShaderType = SHADER_TYPE_GEOMETRY;
            ShaderCI.EntryPoint      = "main";
            ShaderCI.Desc.Name       = "Texture based shading test - GS";
            ShaderCI.Source          = HLSL::TextureBasedShadingRateWithTextureArray_GS.c_str();

            pDevice->CreateShader(ShaderCI, &pGS);
            ASSERT_NE(pGS, nullptr);
        }

        RefCntAutoPtr<IShader> pPS;
        {
            ShaderCI.Desc.ShaderType = SHADER_TYPE_PIXEL;
            ShaderCI.EntryPoint      = "main";
            ShaderCI.Desc.Name       = "Texture based shading test - PS";
            ShaderCI.Source          = HLSL::TextureBasedShadingRateWithTextureArray_PS.c_str();

            pDevice->CreateShader(ShaderCI, &pPS);
            ASSERT_NE(pPS, nullptr);
        }

        PSOCreateInfo.pVS = pVS;
        PSOCreateInfo.pGS = pGS;
        PSOCreateInfo.pPS = pPS;
        pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
        ASSERT_NE(pPSO, nullptr);
    }

    RefCntAutoPtr<ITexture> pRTArray;
    {
        TextureDesc TexDesc;
        TexDesc.Name      = "Render target texture array";
        TexDesc.Type      = RESOURCE_DIM_TEX_2D_ARRAY;
        TexDesc.Width     = SCDesc.Width;
        TexDesc.Height    = SCDesc.Height;
        TexDesc.ArraySize = ArraySize;
        TexDesc.Format    = SCDesc.ColorBufferFormat;
        TexDesc.BindFlags = BIND_RENDER_TARGET;

        pDevice->CreateTexture(TexDesc, nullptr, &pRTArray);
        ASSERT_NE(pRTArray, nullptr);
    }

    auto pSRView = CreateShadingRateTexture(pDevice, pSwapChain, /*SampleCount*/ 1, /*ArraySize*/ ArraySize);
    ASSERT_NE(pSRView, nullptr);

    // Draw
    {
        ITextureView*           pRTVs[] = {pRTArray->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};
        SetRenderTargetsAttribs RTAttrs;
        RTAttrs.NumRenderTargets    = 1;
        RTAttrs.ppRenderTargets     = pRTVs;
        RTAttrs.pShadingRateMap     = pSRView;
        RTAttrs.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
        pContext->SetRenderTargetsExt(RTAttrs);

        const float ClearColor[] = {0.f, 0.f, 0.f, 0.f};
        pContext->ClearRenderTarget(pRTVs[0], ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

        pContext->SetShadingRate(SHADING_RATE_1X1, SHADING_RATE_COMBINER_PASSTHROUGH, SHADING_RATE_COMBINER_OVERRIDE);

        pContext->SetPipelineState(pPSO);

        DrawAttribs drawAttrs{3, DRAW_FLAG_VERIFY_ALL};
        pContext->Draw(drawAttrs);

        pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    }

    // Copy to swapchain
    {
        CopyTextureAttribs CopyAttrs;
        CopyAttrs.pSrcTexture              = pRTArray;
        CopyAttrs.SrcSlice                 = 1;
        CopyAttrs.SrcTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
        CopyAttrs.pDstTexture              = pSwapChain->GetCurrentBackBufferRTV()->GetTexture();
        CopyAttrs.DstSlice                 = 0;
        CopyAttrs.DstTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

        pContext->CopyTexture(CopyAttrs);
    }

    pSwapChain->Present();
}


TEST(VariableShadingRateTest, TextureBasedWithRenderPass)
{
    auto* pEnv    = GPUTestingEnvironment::GetInstance();
    auto* pDevice = pEnv->GetDevice();
    if (!pDevice->GetDeviceInfo().Features.VariableRateShading)
    {
        GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    const auto& SRProps = pDevice->GetAdapterInfo().ShadingRate;
    if (SRProps.Format != SHADING_RATE_FORMAT_PALETTE)
    {
        GTEST_SKIP() << "Palette shading rate format is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_TEXTURE_BASED))
    {
        GTEST_SKIP() << "Shading rate texture is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_SHADING_RATE_SHADER_INPUT))
    {
        GTEST_SKIP() << "SV_ShadingRate pixel shader input is not supported by this device";
    }

    auto* pSwapChain = pEnv->GetSwapChain();
    auto* pContext   = pEnv->GetDeviceContext();

    RefCntAutoPtr<ITestingSwapChain> pTestingSwapChain(pSwapChain, IID_TestingSwapChain);
    if (pTestingSwapChain)
    {
        pContext->Flush();
        pContext->InvalidateState();

        auto deviceType = pDevice->GetDeviceInfo().Type;
        switch (deviceType)
        {
#if D3D12_SUPPORTED
            case RENDER_DEVICE_TYPE_D3D12:
                VariableShadingRateTextureBasedTestReferenceD3D12(pSwapChain);
                break;
#endif

#if VULKAN_SUPPORTED
            case RENDER_DEVICE_TYPE_VULKAN:
                VariableShadingRateTextureBasedTestReferenceVk(pSwapChain);
                break;
#endif

            case RENDER_DEVICE_TYPE_UNDEFINED: // to avoid empty switch
            default:
                LOG_ERROR_AND_THROW("Unsupported device type");
        }

        pTestingSwapChain->TakeSnapshot();
    }
    GPUTestingEnvironment::ScopedReleaseResources EnvironmentAutoReset;

    auto pSRView = CreateShadingRateTexture(pDevice, pSwapChain);
    ASSERT_NE(pSRView, nullptr);

    RefCntAutoPtr<IRenderPass> pRenderPass;
    {
        RenderPassAttachmentDesc Attachments[2];
        Attachments[0].Format       = TEX_FORMAT_RGBA8_UNORM;
        Attachments[0].SampleCount  = 1;
        Attachments[0].InitialState = pSwapChain->GetCurrentBackBufferRTV()->GetTexture()->GetState();
        Attachments[0].FinalState   = RESOURCE_STATE_RENDER_TARGET;
        Attachments[0].LoadOp       = ATTACHMENT_LOAD_OP_CLEAR;
        Attachments[0].StoreOp      = ATTACHMENT_STORE_OP_STORE;

        Attachments[1].Format       = TEX_FORMAT_R8_UINT;
        Attachments[1].SampleCount  = 1;
        Attachments[1].InitialState = pSRView->GetTexture()->GetState();
        Attachments[1].FinalState   = RESOURCE_STATE_SHADING_RATE;
        Attachments[1].LoadOp       = ATTACHMENT_LOAD_OP_LOAD;
        Attachments[1].StoreOp      = ATTACHMENT_STORE_OP_DISCARD;

        SubpassDesc           Subpass;
        AttachmentReference   RTAttachmentRef = {0, RESOURCE_STATE_RENDER_TARGET};
        ShadingRateAttachment SRAttachment    = {{1, RESOURCE_STATE_SHADING_RATE}, SRProps.MaxTileSize[0], SRProps.MaxTileSize[1]};

        Subpass.RenderTargetAttachmentCount = 1;
        Subpass.pRenderTargetAttachments    = &RTAttachmentRef;
        Subpass.pShadingRateAttachment      = &SRAttachment;

        RenderPassDesc RPDesc;
        RPDesc.Name            = "Render pass with shading rate";
        RPDesc.AttachmentCount = _countof(Attachments);
        RPDesc.pAttachments    = Attachments;
        RPDesc.SubpassCount    = 1;
        RPDesc.pSubpasses      = &Subpass;

        pDevice->CreateRenderPass(RPDesc, &pRenderPass);
        ASSERT_NE(pRenderPass, nullptr);
    }

    RefCntAutoPtr<IFramebuffer> pFramebuffer;
    {
        ITextureView* pTexViews[] = {
            pSwapChain->GetCurrentBackBufferRTV(),
            pSRView //
        };

        FramebufferDesc FBDesc;
        FBDesc.Name            = "Framebuffer with shading rate";
        FBDesc.pRenderPass     = pRenderPass;
        FBDesc.AttachmentCount = _countof(pTexViews);
        FBDesc.ppAttachments   = pTexViews;

        pDevice->CreateFramebuffer(FBDesc, &pFramebuffer);
        ASSERT_NE(pFramebuffer, nullptr);
    }

    RefCntAutoPtr<IPipelineState> pPSO;
    {
        GraphicsPipelineStateCreateInfo PSOCreateInfo;

        auto& PSODesc          = PSOCreateInfo.PSODesc;
        auto& GraphicsPipeline = PSOCreateInfo.GraphicsPipeline;

        PSODesc.Name = "Texture based shading test with render pass";

        GraphicsPipeline.PrimitiveTopology                    = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        GraphicsPipeline.RasterizerDesc.CullMode              = CULL_MODE_BACK;
        GraphicsPipeline.RasterizerDesc.FillMode              = FILL_MODE_SOLID;
        GraphicsPipeline.RasterizerDesc.FrontCounterClockwise = False;

        GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
        GraphicsPipeline.ShadingRateFlags             = PIPELINE_SHADING_RATE_FLAG_TEXTURE_BASED;
        GraphicsPipeline.pRenderPass                  = pRenderPass;

        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.ShaderCompiler = SHADER_COMPILER_DXC;

        RefCntAutoPtr<IShader> pVS;
        {
            ShaderCI.Desc.ShaderType = SHADER_TYPE_VERTEX;
            ShaderCI.EntryPoint      = "main";
            ShaderCI.Desc.Name       = "Texture based shading test - VS";
            ShaderCI.Source          = HLSL::TextureBasedShadingRate_VS.c_str();

            pDevice->CreateShader(ShaderCI, &pVS);
            ASSERT_NE(pVS, nullptr);
        }

        RefCntAutoPtr<IShader> pPS;
        {
            ShaderCI.Desc.ShaderType = SHADER_TYPE_PIXEL;
            ShaderCI.EntryPoint      = "main";
            ShaderCI.Desc.Name       = "Texture based shading test - PS";
            ShaderCI.Source          = HLSL::TextureBasedShadingRate_PS.c_str();

            pDevice->CreateShader(ShaderCI, &pPS);
            ASSERT_NE(pPS, nullptr);
        }

        PSOCreateInfo.pVS = pVS;
        PSOCreateInfo.pPS = pPS;
        pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
        ASSERT_NE(pPSO, nullptr);
    }

    {
        OptimizedClearValue    ClearValues[1] = {};
        BeginRenderPassAttribs RPBeginInfo;
        RPBeginInfo.pRenderPass         = pRenderPass;
        RPBeginInfo.pFramebuffer        = pFramebuffer;
        RPBeginInfo.pClearValues        = ClearValues;
        RPBeginInfo.ClearValueCount     = _countof(ClearValues);
        RPBeginInfo.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
        pContext->BeginRenderPass(RPBeginInfo);

        pContext->SetShadingRate(SHADING_RATE_1X1, SHADING_RATE_COMBINER_PASSTHROUGH, SHADING_RATE_COMBINER_OVERRIDE);

        pContext->SetPipelineState(pPSO);

        DrawAttribs drawAttrs{3, DRAW_FLAG_VERIFY_ALL};
        pContext->Draw(drawAttrs);

        pContext->EndRenderPass();
    }

    pSwapChain->Present();
}

// Checks that color, depth and depth-stencil attachments can be used as input attachments
// in a render pass with a shading rate attachment.
TEST(VariableShadingRateTest, RenderPassWithInputAttachments)
{
    GPUTestingEnvironment* pEnv    = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice = pEnv->GetDevice();
    if (!pDevice->GetDeviceInfo().Features.VariableRateShading)
    {
        GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    const ShadingRateProperties& SRProps = pDevice->GetAdapterInfo().ShadingRate;
    if (SRProps.Format != SHADING_RATE_FORMAT_PALETTE)
    {
        GTEST_SKIP() << "Palette shading rate format is not supported by this device";
    }
    if (!(SRProps.CapFlags & SHADING_RATE_CAP_FLAG_TEXTURE_BASED))
    {
        GTEST_SKIP() << "Shading rate texture is not supported by this device";
    }

    GPUTestingEnvironment::ScopedReleaseResources EnvironmentAutoReset;

    for (TEXTURE_FORMAT DepthFormat : {TEX_FORMAT_D32_FLOAT, TEX_FORMAT_D32_FLOAT_S8X24_UINT})
    {
        RenderPassAttachmentDesc Attachments[4];
        Attachments[0].Format       = TEX_FORMAT_RGBA8_UNORM;
        Attachments[0].InitialState = RESOURCE_STATE_RENDER_TARGET;
        Attachments[0].FinalState   = RESOURCE_STATE_INPUT_ATTACHMENT;
        Attachments[0].LoadOp       = ATTACHMENT_LOAD_OP_CLEAR;
        Attachments[0].StoreOp      = ATTACHMENT_STORE_OP_DISCARD;

        Attachments[1].Format         = DepthFormat;
        Attachments[1].InitialState   = RESOURCE_STATE_DEPTH_WRITE;
        Attachments[1].FinalState     = RESOURCE_STATE_INPUT_ATTACHMENT;
        Attachments[1].LoadOp         = ATTACHMENT_LOAD_OP_CLEAR;
        Attachments[1].StoreOp        = ATTACHMENT_STORE_OP_DISCARD;
        Attachments[1].StencilLoadOp  = ATTACHMENT_LOAD_OP_CLEAR;
        Attachments[1].StencilStoreOp = ATTACHMENT_STORE_OP_DISCARD;

        Attachments[2].Format       = TEX_FORMAT_R8_UINT;
        Attachments[2].InitialState = RESOURCE_STATE_SHADING_RATE;
        Attachments[2].FinalState   = RESOURCE_STATE_SHADING_RATE;
        Attachments[2].LoadOp       = ATTACHMENT_LOAD_OP_LOAD;
        Attachments[2].StoreOp      = ATTACHMENT_STORE_OP_DISCARD;

        Attachments[3].Format       = TEX_FORMAT_RGBA8_UNORM;
        Attachments[3].InitialState = RESOURCE_STATE_RENDER_TARGET;
        Attachments[3].FinalState   = RESOURCE_STATE_RENDER_TARGET;
        Attachments[3].LoadOp       = ATTACHMENT_LOAD_OP_CLEAR;
        Attachments[3].StoreOp      = ATTACHMENT_STORE_OP_STORE;

        const AttachmentReference   GBufferRef    = {0, RESOURCE_STATE_RENDER_TARGET};
        const AttachmentReference   DepthRef      = {1, RESOURCE_STATE_DEPTH_WRITE};
        const AttachmentReference   FinalColorRef = {3, RESOURCE_STATE_RENDER_TARGET};
        const ShadingRateAttachment SRAttachment  = {{2, RESOURCE_STATE_SHADING_RATE}, SRProps.MaxTileSize[0], SRProps.MaxTileSize[1]};
        const AttachmentReference   InputAttchRefs[] =
            {
                {0, RESOURCE_STATE_INPUT_ATTACHMENT},
                {ATTACHMENT_UNUSED, RESOURCE_STATE_INPUT_ATTACHMENT},
                {1, RESOURCE_STATE_INPUT_ATTACHMENT},
        };

        SubpassDesc Subpasses[2];
        Subpasses[0].RenderTargetAttachmentCount = 1;
        Subpasses[0].pRenderTargetAttachments    = &GBufferRef;
        Subpasses[0].pDepthStencilAttachment     = &DepthRef;
        Subpasses[0].pShadingRateAttachment      = &SRAttachment;

        Subpasses[1].InputAttachmentCount        = _countof(InputAttchRefs);
        Subpasses[1].pInputAttachments           = InputAttchRefs;
        Subpasses[1].RenderTargetAttachmentCount = 1;
        Subpasses[1].pRenderTargetAttachments    = &FinalColorRef;
        Subpasses[1].pShadingRateAttachment      = &SRAttachment;

        RenderPassDesc RPDesc;
        RPDesc.Name            = "Render pass with shading rate and input attachments";
        RPDesc.AttachmentCount = _countof(Attachments);
        RPDesc.pAttachments    = Attachments;
        RPDesc.SubpassCount    = _countof(Subpasses);
        RPDesc.pSubpasses      = Subpasses;

        RefCntAutoPtr<IRenderPass> pRenderPass;
        pDevice->CreateRenderPass(RPDesc, &pRenderPass);
        EXPECT_NE(pRenderPass, nullptr) << GetTextureFormatAttribs(DepthFormat).Name;
    }
}

// Checks that changes of the shading rate map are applied when the render targets stay the same.
class ShadingRateMapChangeTest : public ::testing::Test
{
protected:
    static constexpr Uint32         RTSize   = 64;
    static constexpr TEXTURE_FORMAT RTFormat = TEX_FORMAT_RGBA8_UNORM;

    using Pixel = std::array<Uint8, 4>;

    void SetUp() override
    {
        GPUTestingEnvironment* pEnv = GPUTestingEnvironment::GetInstance();

        m_pDevice  = pEnv->GetDevice();
        m_pContext = pEnv->GetDeviceContext();
        if (!m_pDevice->GetDeviceInfo().Features.VariableRateShading)
            GTEST_SKIP() << "Variable shading rate is not supported by this device";

        const ShadingRateProperties& SRProps = m_pDevice->GetAdapterInfo().ShadingRate;
        if (SRProps.Format != SHADING_RATE_FORMAT_PALETTE)
            GTEST_SKIP() << "Palette shading rate format is not supported by this device";
        if ((SRProps.CapFlags & SHADING_RATE_CAP_FLAG_TEXTURE_BASED) == 0)
            GTEST_SKIP() << "Shading rate texture is not supported by this device";
        if ((SRProps.CapFlags & SHADING_RATE_CAP_FLAG_PER_PRIMITIVE) == 0)
            GTEST_SKIP() << "Per primitive shading rate is not supported by this device";
        if ((SRProps.Combiners & SHADING_RATE_COMBINER_OVERRIDE) == 0)
            GTEST_SKIP() << "Override shading rate combiner is not supported by this device";

        m_pMapPSO = CreatePSO("Shading rate map change test - with map", PIPELINE_SHADING_RATE_FLAG_TEXTURE_BASED);
        ASSERT_NE(m_pMapPSO, nullptr);
        // The pipeline must use variable shading rate, or the engine disables the combiners in Direct3D12
        m_pNoMapPSO = CreatePSO("Shading rate map change test - without map", PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE);
        ASSERT_NE(m_pNoMapPSO, nullptr);

        {
            TextureDesc Desc;
            Desc.Name      = "Shading rate map change test - render target";
            Desc.Type      = RESOURCE_DIM_TEX_2D;
            Desc.Width     = RTSize;
            Desc.Height    = RTSize;
            Desc.Format    = RTFormat;
            Desc.BindFlags = BIND_RENDER_TARGET;
            m_pDevice->CreateTexture(Desc, nullptr, &m_pRenderTarget);
            ASSERT_NE(m_pRenderTarget, nullptr);
        }

        {
            TextureDesc Desc;
            Desc.Name      = "Shading rate map change test - shading rate map";
            Desc.Type      = RESOURCE_DIM_TEX_2D;
            Desc.Width     = (RTSize + SRProps.MaxTileSize[0] - 1) / SRProps.MaxTileSize[0];
            Desc.Height    = (RTSize + SRProps.MaxTileSize[1] - 1) / SRProps.MaxTileSize[1];
            Desc.Format    = TEX_FORMAT_R8_UINT;
            Desc.BindFlags = BIND_SHADING_RATE;
            m_pDevice->CreateTexture(Desc, nullptr, &m_pShadingRateMap);
            ASSERT_NE(m_pShadingRateMap, nullptr);
        }
        UpdateShadingRateMap(SHADING_RATE_2X2);
    }

    void TearDown() override
    {
        // The context must not keep the objects of the test
        m_pContext->Flush();
        m_pContext->InvalidateState();
    }

    void UpdateShadingRateMap(SHADING_RATE Rate)
    {
        const TextureDesc&       Desc = m_pShadingRateMap->GetDesc();
        const std::vector<Uint8> Rates(size_t{Desc.Width} * size_t{Desc.Height}, static_cast<Uint8>(Rate));
        m_pContext->UpdateTexture(m_pShadingRateMap, 0, 0, Box{0, Desc.Width, 0, Desc.Height}, TextureSubResData{Rates.data(), Desc.Width},
                                  RESOURCE_STATE_TRANSITION_MODE_TRANSITION, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }

    void SetRenderTarget(bool UseShadingRateMap)
    {
        ITextureView* pRTVs[] = {m_pRenderTarget->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};

        SetRenderTargetsAttribs RTAttribs;
        RTAttribs.NumRenderTargets    = _countof(pRTVs);
        RTAttribs.ppRenderTargets     = pRTVs;
        RTAttribs.pShadingRateMap     = UseShadingRateMap ? m_pShadingRateMap->GetDefaultView(TEXTURE_VIEW_SHADING_RATE) : nullptr;
        RTAttribs.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
        m_pContext->SetRenderTargetsExt(RTAttribs);
    }

    void ClearRenderTarget(const float (&Color)[4])
    {
        m_pContext->ClearRenderTarget(m_pRenderTarget->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), Color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }

    void Draw(IPipelineState* pPSO, SHADING_RATE_COMBINER TextureCombiner = SHADING_RATE_COMBINER_OVERRIDE)
    {
        m_pContext->SetPipelineState(pPSO);
        m_pContext->SetShadingRate(SHADING_RATE_1X1, SHADING_RATE_COMBINER_PASSTHROUGH, TextureCombiner);
        m_pContext->Draw(DrawAttribs{3, DRAW_FLAG_VERIFY_ALL});
    }

    void DrawRightHalf(IPipelineState* pPSO, SHADING_RATE_COMBINER TextureCombiner = SHADING_RATE_COMBINER_OVERRIDE)
    {
        Viewport VP{RTSize / 2, RTSize};
        VP.TopLeftX = static_cast<float>(RTSize / 2);
        m_pContext->SetViewports(1, &VP, RTSize, RTSize);
        Draw(pPSO, TextureCombiner);
    }

    void DrawRightHalfWithoutMap()
    {
        // In Direct3D12, the override combiner makes a map that is still bound visible in the pixels.
        // In Vulkan, the validation layers report the wrong render pass. The override combiner is not used there because
        // the AMD driver keeps applying the map of a previous render pass in the same command buffer.
        DrawRightHalf(m_pNoMapPSO, m_pDevice->GetDeviceInfo().IsVulkanDevice() ? SHADING_RATE_COMBINER_PASSTHROUGH : SHADING_RATE_COMBINER_OVERRIDE);
    }

    // Submits the commands and reads the pixels of the render target
    void ReadPixels(std::vector<Pixel>& Pixels)
    {
        TextureDesc Desc    = m_pRenderTarget->GetDesc();
        Desc.Name           = "Shading rate map change test - staging texture";
        Desc.Usage          = USAGE_STAGING;
        Desc.BindFlags      = BIND_NONE;
        Desc.CPUAccessFlags = CPU_ACCESS_READ;
        RefCntAutoPtr<ITexture> pStagingTexture;
        m_pDevice->CreateTexture(Desc, nullptr, &pStagingTexture);
        ASSERT_NE(pStagingTexture, nullptr);

        // Render targets must be unbound before the copy
        m_pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        m_pContext->CopyTexture(CopyTextureAttribs{m_pRenderTarget, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                                   pStagingTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION});
        m_pContext->WaitForIdle();

        MappedTextureSubresource MappedData;
        m_pContext->MapTextureSubresource(pStagingTexture, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
        ASSERT_NE(MappedData.pData, nullptr);

        Pixels.resize(size_t{RTSize} * size_t{RTSize});
        for (Uint32 y = 0; y < RTSize; ++y)
            std::memcpy(&Pixels[size_t{y} * RTSize], static_cast<const Uint8*>(MappedData.pData) + y * MappedData.Stride, RTSize * sizeof(Pixel));
        m_pContext->UnmapTextureSubresource(pStagingTexture, 0, 0);
    }

    template <typename GetExpectedPixelType>
    static void CheckPixels(const std::vector<Pixel>& Pixels, Uint32 StartX, Uint32 EndX, GetExpectedPixelType&& GetExpectedPixel)
    {
        Uint32 NumMismatches = 0;
        for (Uint32 y = 0; y < RTSize; ++y)
        {
            for (Uint32 x = StartX; x < EndX; ++x)
            {
                if (Pixels[size_t{y} * RTSize + x] != GetExpectedPixel(x, y))
                    ++NumMismatches;
            }
        }
        EXPECT_EQ(0u, NumMismatches) << "in columns " << StartX << " to " << EndX - 1;
    }

    // Checks that every pixel was shaded individually
    static void CheckFullShadingRate(const std::vector<Pixel>& Pixels, Uint32 StartX, Uint32 EndX)
    {
        CheckPixels(Pixels, StartX, EndX, [](Uint32 x, Uint32 y) {
            return Pixel{{static_cast<Uint8>((x & 1u) * 255u), static_cast<Uint8>((y & 1u) * 255u), 0, 255}};
        });
    }

    // Checks that all pixels were drawn and that every 2x2 block was shaded once
    static void CheckCoarseShadingRate(const std::vector<Pixel>& Pixels, Uint32 StartX, Uint32 EndX)
    {
        CheckPixels(Pixels, StartX, EndX, [&Pixels](Uint32 x, Uint32 y) {
            Pixel Expected = Pixels[size_t{y & ~1u} * RTSize + (x & ~1u)];
            Expected[3]    = 255;
            return Expected;
        });
    }

private:
    RefCntAutoPtr<IPipelineState> CreatePSO(const char* Name, PIPELINE_SHADING_RATE_FLAGS ShadingRateFlags)
    {
        static constexpr char VSSource[] = R"(
float4 main(uint VertId : SV_VertexID) : SV_Position
{
    return float4(float2(VertId >> 1, VertId & 1) * 4.0 - 1.0, 0.0, 1.0);
}
)";
        // Neighboring pixels only get different colors if they are shaded individually
        static constexpr char PSSource[] = R"(
float4 main(float4 Pos : SV_Position) : SV_Target
{
    uint2 Coord = uint2(Pos.xy);
    return float4(Coord.x & 1u, Coord.y & 1u, 0.0, 1.0);
}
)";

        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.EntryPoint     = "main";

        RefCntAutoPtr<IShader> pVS;
        ShaderCI.Desc   = {"Shading rate map change test - VS", SHADER_TYPE_VERTEX, true};
        ShaderCI.Source = VSSource;
        m_pDevice->CreateShader(ShaderCI, &pVS);

        RefCntAutoPtr<IShader> pPS;
        ShaderCI.Desc   = {"Shading rate map change test - PS", SHADER_TYPE_PIXEL, true};
        ShaderCI.Source = PSSource;
        m_pDevice->CreateShader(ShaderCI, &pPS);

        GraphicsPipelineStateCreateInfo PSOCreateInfo;
        PSOCreateInfo.PSODesc.Name = Name;
        PSOCreateInfo.pVS          = pVS;
        PSOCreateInfo.pPS          = pPS;

        GraphicsPipelineDesc& GraphicsPipeline        = PSOCreateInfo.GraphicsPipeline;
        GraphicsPipeline.NumRenderTargets             = 1;
        GraphicsPipeline.RTVFormats[0]                = RTFormat;
        GraphicsPipeline.PrimitiveTopology            = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        GraphicsPipeline.RasterizerDesc.CullMode      = CULL_MODE_NONE;
        GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
        GraphicsPipeline.ShadingRateFlags             = ShadingRateFlags;

        RefCntAutoPtr<IPipelineState> pPSO;
        m_pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
        return pPSO;
    }

protected:
    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    IRenderDevice*  m_pDevice  = nullptr;
    IDeviceContext* m_pContext = nullptr;

    RefCntAutoPtr<IPipelineState> m_pMapPSO;
    RefCntAutoPtr<IPipelineState> m_pNoMapPSO;
    RefCntAutoPtr<ITexture>       m_pRenderTarget;
    RefCntAutoPtr<ITexture>       m_pShadingRateMap;
};

TEST_F(ShadingRateMapChangeTest, RemoveMap)
{
    SetRenderTarget(true);
    ClearRenderTarget({0.f, 0.f, 0.f, 0.f});
    Draw(m_pMapPSO);

    SetRenderTarget(false);
    DrawRightHalfWithoutMap();

    std::vector<Pixel> Pixels;
    ASSERT_NO_FATAL_FAILURE(ReadPixels(Pixels));
    CheckCoarseShadingRate(Pixels, 0, RTSize / 2);
    CheckFullShadingRate(Pixels, RTSize / 2, RTSize);
}

// The clear may still be pending when the map is removed
TEST_F(ShadingRateMapChangeTest, RemoveMapAfterClear)
{
    SetRenderTarget(true);
    ClearRenderTarget({0.f, 0.f, 1.f, 1.f});

    SetRenderTarget(false);
    DrawRightHalfWithoutMap();

    std::vector<Pixel> Pixels;
    ASSERT_NO_FATAL_FAILURE(ReadPixels(Pixels));
    CheckPixels(Pixels, 0, RTSize / 2, [](Uint32, Uint32) { return Pixel{{0, 0, 255, 255}}; });
    CheckFullShadingRate(Pixels, RTSize / 2, RTSize);
}

// The map must be transitioned back to the shading rate state when it is set again
TEST_F(ShadingRateMapChangeTest, UpdateMap)
{
    SetRenderTarget(true);
    ClearRenderTarget({0.f, 0.f, 0.f, 0.f});
    Draw(m_pMapPSO);

    // Leave the map in the copy destination state
    m_pContext->TransitionResourceState(StateTransitionDesc{m_pShadingRateMap, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_COPY_DEST, STATE_TRANSITION_FLAG_UPDATE_STATE});
    UpdateShadingRateMap(SHADING_RATE_1X1);
    ASSERT_EQ(RESOURCE_STATE_COPY_DEST, m_pShadingRateMap->GetState());

    SetRenderTarget(true);
    EXPECT_EQ(RESOURCE_STATE_SHADING_RATE, m_pShadingRateMap->GetState());
    DrawRightHalf(m_pMapPSO);

    std::vector<Pixel> Pixels;
    ASSERT_NO_FATAL_FAILURE(ReadPixels(Pixels));
    CheckCoarseShadingRate(Pixels, 0, RTSize / 2);
    CheckFullShadingRate(Pixels, RTSize / 2, RTSize);
}

} // namespace
