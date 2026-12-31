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


#include <array>
#include <cstring>

#include "GPUTestingEnvironment.hpp"

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

// A backend may defer the clears of bound render targets until rendering begins, which Vulkan does
// with dynamic rendering. These tests use a cleared texture for something else before anything is drawn.

namespace
{

using Pixel = std::array<Uint8, 4>;

constexpr Uint32 TexSize = 64;

constexpr float InitialColor[4] = {1.f, 0.f, 0.f, 1.f};
constexpr float ClearColor[4]   = {0.f, 0.f, 1.f, 1.f};
constexpr float ClearColor2[4]  = {1.f, 1.f, 0.f, 1.f};

constexpr Pixel InitialPixel = {255, 0, 0, 255};
constexpr Pixel ClearPixel   = {0, 0, 255, 255};
constexpr Pixel ClearPixel2  = {255, 255, 0, 255};
constexpr Pixel UpdatePixel  = {0, 255, 0, 255};

const char* const CopyCS = R"(
#ifndef VK_IMAGE_FORMAT
#   define VK_IMAGE_FORMAT(x)
#endif

Texture2D<float4> g_Src;

VK_IMAGE_FORMAT("rgba8") RWTexture2D</*format=rgba8*/ float4> g_Dst;

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    g_Dst[DTid.xy] = g_Src.Load(int3(DTid.xy, 0));
}
)";

const char* const DrawVS = R"(
float4 main(uint VertId : SV_VertexID) : SV_Position
{
    return float4(float2(VertId >> 1, VertId & 1) * 4.0 - 1.0, 0.0, 1.0);
}
)";

const char* const DrawPS = R"(
Texture2D<float4> g_Src;

float4 main(float4 Pos : SV_Position) : SV_Target
{
    return g_Src.Load(int3(Pos.xy, 0));
}
)";

class PendingClearsTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        GPUTestingEnvironment* pEnv = GPUTestingEnvironment::GetInstance();

        m_pDevice  = pEnv->GetDevice();
        m_pContext = pEnv->GetDeviceContext();
    }

    void TearDown() override
    {
        // The context must not keep the objects of the test
        m_pContext->Flush();
        m_pContext->InvalidateState();
    }

    RefCntAutoPtr<ITexture> CreateTexture(const char*    Name,
                                          BIND_FLAGS     BindFlags,
                                          Uint32         SampleCount = 1,
                                          Uint32         MipLevels   = 1,
                                          TEXTURE_FORMAT Format      = TEX_FORMAT_RGBA8_UNORM)
    {
        TextureDesc Desc;
        Desc.Name        = Name;
        Desc.Type        = RESOURCE_DIM_TEX_2D;
        Desc.Width       = TexSize;
        Desc.Height      = TexSize;
        Desc.Format      = Format;
        Desc.SampleCount = SampleCount;
        Desc.MipLevels   = MipLevels;
        Desc.BindFlags   = BindFlags;
        if (MipLevels > 1)
            Desc.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;

        RefCntAutoPtr<ITexture> pTexture;
        m_pDevice->CreateTexture(Desc, nullptr, &pTexture);
        return pTexture;
    }

    static ITextureView* GetRTV(ITexture* pTexture)
    {
        return pTexture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    }

    // Binds the render target and clears it. Nothing is drawn, so the clear may be deferred.
    void Clear(ITexture* pTexture, const float (&Color)[4])
    {
        ITextureView* pRTVs[] = {GetRTV(pTexture)};
        m_pContext->SetRenderTargets(1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        m_pContext->ClearRenderTarget(pRTVs[0], Color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }

    void UnbindAndFlush()
    {
        m_pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        m_pContext->Flush();
    }

    // Submits the initial color, which is what a command reads if it is recorded before the clear of the test
    void Initialize(ITexture* pTexture)
    {
        Clear(pTexture, InitialColor);
        UnbindAndFlush();
    }

    RefCntAutoPtr<IShader> CreateShader(const char* Name, SHADER_TYPE Type, const char* Source)
    {
        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.ShaderCompiler = GPUTestingEnvironment::GetInstance()->GetDefaultCompiler(ShaderCI.SourceLanguage);
        ShaderCI.Desc           = {Name, Type, true};
        ShaderCI.EntryPoint     = "main";
        ShaderCI.Source         = Source;

        RefCntAutoPtr<IShader> pShader;
        m_pDevice->CreateShader(ShaderCI, &pShader);
        return pShader;
    }

    RefCntAutoPtr<IPipelineState> CreateCopyPSO()
    {
        RefCntAutoPtr<IShader> pCS = CreateShader("Pending clears test - CS", SHADER_TYPE_COMPUTE, CopyCS);

        ComputePipelineStateCreateInfo PSOCreateInfo;
        PSOCreateInfo.PSODesc.Name                               = "Pending clears test - copy";
        PSOCreateInfo.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
        PSOCreateInfo.pCS                                        = pCS;

        RefCntAutoPtr<IPipelineState> pPSO;
        m_pDevice->CreateComputePipelineState(PSOCreateInfo, &pPSO);
        return pPSO;
    }

    // Creates the binding that copies the source texture to the destination with a compute shader
    static RefCntAutoPtr<IShaderResourceBinding> CreateCopySRB(IPipelineState* pPSO, ITexture* pSrc, ITexture* pDst)
    {
        RefCntAutoPtr<IShaderResourceBinding> pSRB;
        pPSO->CreateShaderResourceBinding(&pSRB, true);
        if (pSRB)
        {
            pSRB->GetVariableByName(SHADER_TYPE_COMPUTE, "g_Src")->Set(pSrc->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
            pSRB->GetVariableByName(SHADER_TYPE_COMPUTE, "g_Dst")->Set(pDst->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
        }
        return pSRB;
    }

    void Dispatch()
    {
        m_pContext->DispatchCompute(DispatchComputeAttribs{TexSize / 8, TexSize / 8, 1});
    }

    // Submits the commands and checks the left and right halves of a mip level
    void CheckTexture(ITexture* pTexture, const Pixel& Left, const Pixel& Right, Uint32 Mip = 0)
    {
        const Uint32 Size = TexSize >> Mip;

        TextureDesc Desc;
        Desc.Name           = "Pending clears test staging texture";
        Desc.Type           = RESOURCE_DIM_TEX_2D;
        Desc.Width          = Size;
        Desc.Height         = Size;
        Desc.Format         = TEX_FORMAT_RGBA8_UNORM;
        Desc.Usage          = USAGE_STAGING;
        Desc.CPUAccessFlags = CPU_ACCESS_READ;
        RefCntAutoPtr<ITexture> pStagingTexture;
        m_pDevice->CreateTexture(Desc, nullptr, &pStagingTexture);
        ASSERT_NE(pStagingTexture, nullptr);

        m_pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

        CopyTextureAttribs CopyAttribs{pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                       pStagingTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
        CopyAttribs.SrcMipLevel = Mip;
        m_pContext->CopyTexture(CopyAttribs);
        m_pContext->WaitForIdle();

        MappedTextureSubresource MappedData;
        m_pContext->MapTextureSubresource(pStagingTexture, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
        ASSERT_NE(MappedData.pData, nullptr);

        Uint32 NumMismatches = 0;
        Pixel  FirstMismatch{};
        for (Uint32 y = 0; y < Size; ++y)
        {
            for (Uint32 x = 0; x < Size; ++x)
            {
                Pixel Actual;
                std::memcpy(Actual.data(), static_cast<const Uint8*>(MappedData.pData) + y * MappedData.Stride + x * sizeof(Pixel), sizeof(Pixel));
                if (Actual != (x < Size / 2 ? Left : Right) && NumMismatches++ == 0)
                    FirstMismatch = Actual;
            }
        }
        m_pContext->UnmapTextureSubresource(pStagingTexture, 0, 0);

        EXPECT_EQ(0u, NumMismatches) << "in mip level " << Mip << ", first wrong pixel: " << ::testing::PrintToString(FirstMismatch);
    }

    bool ComputeShadersSupported() const
    {
        return m_pDevice->GetDeviceInfo().Features.ComputeShaders;
    }

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    IRenderDevice*  m_pDevice  = nullptr;
    IDeviceContext* m_pContext = nullptr;
};

TEST_F(PendingClearsTest, Resolve)
{
    if ((m_pDevice->GetTextureFormatInfoExt(TEX_FORMAT_RGBA8_UNORM).SampleCounts & SAMPLE_COUNT_4) == 0)
        GTEST_SKIP() << "4x multisampling is not supported by this device";

    RefCntAutoPtr<ITexture> pSrc = CreateTexture("Pending clears test multi-sampled target", BIND_RENDER_TARGET, 4);
    RefCntAutoPtr<ITexture> pDst = CreateTexture("Pending clears test resolve destination", BIND_RENDER_TARGET);
    ASSERT_TRUE(pSrc && pDst);
    Initialize(pSrc);

    Clear(pSrc, ClearColor);
    ResolveTextureSubresourceAttribs ResolveAttribs;
    ResolveAttribs.SrcTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    ResolveAttribs.DstTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    m_pContext->ResolveTextureSubresource(pSrc, pDst, ResolveAttribs);

    CheckTexture(pDst, ClearPixel, ClearPixel);
}

TEST_F(PendingClearsTest, GenerateMips)
{
    RefCntAutoPtr<ITexture> pTexture = CreateTexture("Pending clears test texture with mips", BIND_RENDER_TARGET | BIND_SHADER_RESOURCE, 1, 3);
    ASSERT_NE(pTexture, nullptr);
    Initialize(pTexture);

    Clear(pTexture, ClearColor);
    m_pContext->GenerateMips(pTexture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));

    for (Uint32 Mip = 0; Mip < 3; ++Mip)
        CheckTexture(pTexture, ClearPixel, ClearPixel, Mip);
}

TEST_F(PendingClearsTest, UpdateTexture)
{
    RefCntAutoPtr<ITexture> pTexture = CreateTexture("Pending clears test updated texture", BIND_RENDER_TARGET);
    ASSERT_NE(pTexture, nullptr);
    Initialize(pTexture);

    std::array<Pixel, TexSize / 2 * TexSize> Data;
    Data.fill(UpdatePixel);

    // Update the left half
    Clear(pTexture, ClearColor);
    m_pContext->UpdateTexture(pTexture, 0, 0, Box{0, TexSize / 2, 0, TexSize},
                              TextureSubResData{Data.data(), TexSize / 2 * sizeof(Pixel)},
                              RESOURCE_STATE_TRANSITION_MODE_NONE, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    CheckTexture(pTexture, UpdatePixel, ClearPixel);
}

TEST_F(PendingClearsTest, CommitShaderResources)
{
    if (!ComputeShadersSupported())
        GTEST_SKIP() << "Compute shaders are not supported by this device";

    RefCntAutoPtr<ITexture> pTexture  = CreateTexture("Pending clears test texture", BIND_RENDER_TARGET | BIND_SHADER_RESOURCE);
    RefCntAutoPtr<ITexture> pTexture2 = CreateTexture("Pending clears test texture 2", BIND_RENDER_TARGET | BIND_SHADER_RESOURCE);
    RefCntAutoPtr<ITexture> pDst      = CreateTexture("Pending clears test destination", BIND_UNORDERED_ACCESS);
    ASSERT_TRUE(pTexture && pTexture2 && pDst);
    Initialize(pTexture);
    Initialize(pTexture2);

    RefCntAutoPtr<IPipelineState> pPSO = CreateCopyPSO();
    ASSERT_NE(pPSO, nullptr);
    RefCntAutoPtr<IShaderResourceBinding> pSRB = CreateCopySRB(pPSO, pTexture, pDst);
    ASSERT_NE(pSRB, nullptr);

    ITextureView* pRTVs[] = {GetRTV(pTexture), GetRTV(pTexture2)};
    m_pContext->SetRenderTargets(2, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    m_pContext->ClearRenderTarget(pRTVs[0], ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    m_pContext->ClearRenderTarget(pRTVs[1], ClearColor2, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    m_pContext->SetPipelineState(pPSO);
    m_pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Dispatch();

    CheckTexture(pDst, ClearPixel, ClearPixel);
    CheckTexture(pTexture, ClearPixel, ClearPixel);
    CheckTexture(pTexture2, ClearPixel2, ClearPixel2);
}

TEST_F(PendingClearsTest, TransitionShaderResources)
{
    if (!ComputeShadersSupported())
        GTEST_SKIP() << "Compute shaders are not supported by this device";

    RefCntAutoPtr<ITexture> pTexture = CreateTexture("Pending clears test texture", BIND_RENDER_TARGET | BIND_SHADER_RESOURCE);
    RefCntAutoPtr<ITexture> pDst     = CreateTexture("Pending clears test destination", BIND_UNORDERED_ACCESS);
    ASSERT_TRUE(pTexture && pDst);
    Initialize(pTexture);

    RefCntAutoPtr<IPipelineState> pPSO = CreateCopyPSO();
    ASSERT_NE(pPSO, nullptr);
    RefCntAutoPtr<IShaderResourceBinding> pSRB = CreateCopySRB(pPSO, pTexture, pDst);
    ASSERT_NE(pSRB, nullptr);

    Clear(pTexture, ClearColor);
    m_pContext->TransitionShaderResources(pSRB);
    m_pContext->SetPipelineState(pPSO);
    m_pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_VERIFY);
    Dispatch();

    CheckTexture(pDst, ClearPixel, ClearPixel);
}

TEST_F(PendingClearsTest, CommitDepthTexture)
{
    if (!ComputeShadersSupported())
        GTEST_SKIP() << "Compute shaders are not supported by this device";

    RefCntAutoPtr<ITexture> pDepth = CreateTexture("Pending clears test depth texture", BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE, 1, 1, TEX_FORMAT_D32_FLOAT);
    RefCntAutoPtr<ITexture> pDst   = CreateTexture("Pending clears test destination", BIND_UNORDERED_ACCESS);
    ASSERT_TRUE(pDepth && pDst);

    RefCntAutoPtr<IPipelineState> pPSO = CreateCopyPSO();
    ASSERT_NE(pPSO, nullptr);
    RefCntAutoPtr<IShaderResourceBinding> pSRB = CreateCopySRB(pPSO, pDepth, pDst);
    ASSERT_NE(pSRB, nullptr);

    ITextureView* pDSV = pDepth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);

    const auto ClearDepth = [&](float Depth) {
        m_pContext->SetRenderTargets(0, nullptr, pDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        m_pContext->ClearDepthStencil(pDSV, CLEAR_DEPTH_FLAG, Depth, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    };
    ClearDepth(1.f);
    UnbindAndFlush();

    ClearDepth(0.2f);
    m_pContext->SetPipelineState(pPSO);
    m_pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Dispatch();

    const Pixel DepthPixel = {51, 0, 0, 255};
    CheckTexture(pDst, DepthPixel, DepthPixel);
}

// Rendering continues after another texture is transitioned
TEST_F(PendingClearsTest, DrawWithOtherTexture)
{
    RefCntAutoPtr<ITexture> pTexture = CreateTexture("Pending clears test texture", BIND_RENDER_TARGET);
    RefCntAutoPtr<ITexture> pOther   = CreateTexture("Pending clears test other texture", BIND_RENDER_TARGET | BIND_SHADER_RESOURCE);
    ASSERT_TRUE(pTexture && pOther);
    Initialize(pTexture);
    Initialize(pOther);

    RefCntAutoPtr<IShader> pVS = CreateShader("Pending clears test - VS", SHADER_TYPE_VERTEX, DrawVS);
    RefCntAutoPtr<IShader> pPS = CreateShader("Pending clears test - PS", SHADER_TYPE_PIXEL, DrawPS);

    GraphicsPipelineStateCreateInfo PSOCreateInfo;
    PSOCreateInfo.PSODesc.Name                                  = "Pending clears test - draw";
    PSOCreateInfo.PSODesc.ResourceLayout.DefaultVariableType    = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
    PSOCreateInfo.pVS                                           = pVS;
    PSOCreateInfo.pPS                                           = pPS;
    PSOCreateInfo.GraphicsPipeline.PrimitiveTopology            = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    PSOCreateInfo.GraphicsPipeline.RasterizerDesc.CullMode      = CULL_MODE_NONE;
    PSOCreateInfo.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    PSOCreateInfo.GraphicsPipeline.NumRenderTargets             = 1;
    PSOCreateInfo.GraphicsPipeline.RTVFormats[0]                = TEX_FORMAT_RGBA8_UNORM;
    RefCntAutoPtr<IPipelineState> pPSO;
    m_pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
    ASSERT_NE(pPSO, nullptr);

    RefCntAutoPtr<IShaderResourceBinding> pSRB;
    pPSO->CreateShaderResourceBinding(&pSRB, true);
    ASSERT_NE(pSRB, nullptr);
    pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_Src")->Set(pOther->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));

    Clear(pTexture, ClearColor);
    m_pContext->SetPipelineState(pPSO);
    m_pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    // Draw to the left half
    const Viewport VP{TexSize / 2, TexSize};
    m_pContext->SetViewports(1, &VP, TexSize, TexSize);
    m_pContext->Draw(DrawAttribs{3, DRAW_FLAG_VERIFY_ALL});

    CheckTexture(pTexture, InitialPixel, ClearPixel);
}

} // namespace
