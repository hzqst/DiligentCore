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

#include "GPUTestingEnvironment.hpp"

#include <cstring>
#include <vector>

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

constexpr Uint32 kTextureSize = 64;

constexpr char kReadDepthCS[] = R"(
Texture2D<float> g_Depth;

RWTexture2D<float4 /*format = rgba32f*/> g_Output;

[numthreads(8, 8, 1)]
void main(uint3 Id : SV_DispatchThreadID)
{
    g_Output[Id.xy] = float4(g_Depth.Load(int3(Id.xy, 0)), 0.0, 0.0, 1.0);
}
)";

// Tests depth textures whose format is typeless. The backend must treat them as depth textures everywhere,
// which the validation layers check.
class TypelessDepthTextureTest : public testing::TestWithParam<TEXTURE_FORMAT>
{
protected:
    void SetUp() override
    {
        const RenderDeviceInfo& DeviceInfo = GPUTestingEnvironment::GetInstance()->GetDevice()->GetDeviceInfo();
        if (!DeviceInfo.IsD3DDevice() && !DeviceInfo.IsVulkanDevice())
            GTEST_SKIP() << "This test covers Direct3D and Vulkan backends only";
    }

    static RefCntAutoPtr<ITexture> CreateTexture(const char* Name, TEXTURE_FORMAT Format, BIND_FLAGS BindFlags, const TextureData* pInitData = nullptr)
    {
        TextureDesc TexDesc;
        TexDesc.Name      = Name;
        TexDesc.Type      = RESOURCE_DIM_TEX_2D;
        TexDesc.Width     = kTextureSize;
        TexDesc.Height    = kTextureSize;
        TexDesc.Format    = Format;
        TexDesc.BindFlags = BindFlags;

        RefCntAutoPtr<ITexture> pTexture;
        GPUTestingEnvironment::GetInstance()->GetDevice()->CreateTexture(TexDesc, pInitData, &pTexture);
        return pTexture;
    }

    static RefCntAutoPtr<ITexture> CreateDepthTexture(const char* Name, const TextureData* pInitData = nullptr)
    {
        return CreateTexture(Name, GetParam(), BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL, pInitData);
    }

    static void CopyTexture(ITexture* pSrc, ITexture* pDst)
    {
        CopyTextureAttribs CopyAttribs{pSrc, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, pDst, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
        GPUTestingEnvironment::GetInstance()->GetDeviceContext()->CopyTexture(CopyAttribs);
    }

    // Reads the first component of every texel.
    template <typename ComponentType>
    static void ReadBack(ITexture* pTexture, std::vector<ComponentType>& Values)
    {
        GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
        IDeviceContext*        pContext = pEnv->GetDeviceContext();

        TextureDesc StagingDesc    = pTexture->GetDesc();
        StagingDesc.Name           = "Typeless depth test staging texture";
        StagingDesc.Usage          = USAGE_STAGING;
        StagingDesc.BindFlags      = BIND_NONE;
        StagingDesc.CPUAccessFlags = CPU_ACCESS_READ;

        RefCntAutoPtr<ITexture> pStaging;
        pEnv->GetDevice()->CreateTexture(StagingDesc, nullptr, &pStaging);
        ASSERT_NE(pStaging, nullptr);

        CopyTexture(pTexture, pStaging);
        pContext->WaitForIdle();

        MappedTextureSubresource Mapped;
        pContext->MapTextureSubresource(pStaging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, Mapped);
        ASSERT_NE(Mapped.pData, nullptr);

        const Uint32 TexelSize = GetTextureFormatAttribs(StagingDesc.Format).GetElementSize();
        Values.clear();
        for (Uint32 y = 0; y < kTextureSize; ++y)
        {
            const Uint8* pRow = static_cast<const Uint8*>(Mapped.pData) + size_t{y} * static_cast<size_t>(Mapped.Stride);
            for (Uint32 x = 0; x < kTextureSize; ++x)
            {
                ComponentType Value;
                std::memcpy(&Value, pRow + size_t{x} * size_t{TexelSize}, sizeof(Value));
                Values.push_back(Value);
            }
        }
        pContext->UnmapTextureSubresource(pStaging, 0, 0);
    }

    // Initializes a depth texture with a different value in every texel, copies it and reads the copy back.
    template <typename ComponentType>
    static void TestInitialDataAndCopy(ComponentType Scale)
    {
        std::vector<ComponentType> Expected(size_t{kTextureSize} * size_t{kTextureSize});
        for (size_t i = 0; i < Expected.size(); ++i)
            Expected[i] = static_cast<ComponentType>(static_cast<ComponentType>(i) * Scale);

        TextureSubResData SubresData{Expected.data(), Uint64{kTextureSize} * sizeof(ComponentType)};
        TextureData       InitData{&SubresData, 1};

        RefCntAutoPtr<ITexture> pSrc = CreateDepthTexture("Typeless depth test source", &InitData);
        RefCntAutoPtr<ITexture> pDst = CreateDepthTexture("Typeless depth test destination");
        ASSERT_NE(pSrc, nullptr);
        ASSERT_NE(pDst, nullptr);

        CopyTexture(pSrc, pDst);

        std::vector<ComponentType> Actual;
        ReadBack(pDst, Actual);
        EXPECT_EQ(Expected, Actual);
    }
};

TEST_P(TypelessDepthTextureTest, InitialDataAndCopy)
{
    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    if (GetParam() == TEX_FORMAT_R32_TYPELESS)
        TestInitialDataAndCopy<float>(1.f / static_cast<float>(kTextureSize * kTextureSize));
    else
        TestInitialDataAndCopy<Uint16>(15);
}

TEST_P(TypelessDepthTextureTest, ClearAndReadInShader)
{
    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();
    if (!pDevice->GetDeviceInfo().Features.ComputeShaders)
        GTEST_SKIP() << "Compute shaders are not supported by this device";

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    RefCntAutoPtr<ITexture> pDepth  = CreateDepthTexture("Typeless depth test texture");
    RefCntAutoPtr<ITexture> pOutput = CreateTexture("Typeless depth test output", TEX_FORMAT_RGBA32_FLOAT, BIND_UNORDERED_ACCESS);
    ASSERT_NE(pDepth, nullptr);
    ASSERT_NE(pOutput, nullptr);

    constexpr float ClearDepth = 0.25f;

    ITextureView* pDSV = pDepth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
    pContext->SetRenderTargets(0, nullptr, pDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->ClearDepthStencil(pDSV, CLEAR_DEPTH_FLAG, ClearDepth, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    ShaderCreateInfo ShaderCI;
    ShaderCI.Source          = kReadDepthCS;
    ShaderCI.EntryPoint      = "main";
    ShaderCI.SourceLanguage  = SHADER_SOURCE_LANGUAGE_HLSL;
    ShaderCI.ShaderCompiler  = pEnv->GetDefaultCompiler(ShaderCI.SourceLanguage);
    ShaderCI.Desc.Name       = "Typeless depth test CS";
    ShaderCI.Desc.ShaderType = SHADER_TYPE_COMPUTE;

    RefCntAutoPtr<IShader> pCS;
    pDevice->CreateShader(ShaderCI, &pCS);
    ASSERT_NE(pCS, nullptr);

    ComputePipelineStateCreateInfo PSOCreateInfo;
    PSOCreateInfo.PSODesc.Name                               = "Typeless depth test PSO";
    PSOCreateInfo.PSODesc.PipelineType                       = PIPELINE_TYPE_COMPUTE;
    PSOCreateInfo.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
    PSOCreateInfo.pCS                                        = pCS;

    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateComputePipelineState(PSOCreateInfo, &pPSO);
    ASSERT_NE(pPSO, nullptr);

    RefCntAutoPtr<IShaderResourceBinding> pSRB;
    pPSO->CreateShaderResourceBinding(&pSRB, true);
    ASSERT_NE(pSRB, nullptr);
    pSRB->GetVariableByName(SHADER_TYPE_COMPUTE, "g_Depth")->Set(pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    pSRB->GetVariableByName(SHADER_TYPE_COMPUTE, "g_Output")->Set(pOutput->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));

    pContext->SetPipelineState(pPSO);
    pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->DispatchCompute(DispatchComputeAttribs{kTextureSize / 8, kTextureSize / 8, 1});

    std::vector<float> Actual;
    ReadBack(pOutput, Actual);
    ASSERT_EQ(Actual.size(), size_t{kTextureSize} * size_t{kTextureSize});

    // 16-bit depth can't represent the clear value exactly.
    constexpr float Tolerance = 1.f / 65535.f;
    for (size_t i = 0; i < Actual.size(); ++i)
        ASSERT_NEAR(ClearDepth, Actual[i], Tolerance) << "Texel " << i;
}

INSTANTIATE_TEST_SUITE_P(TypelessDepthTexture,
                         TypelessDepthTextureTest,
                         testing::Values(TEX_FORMAT_R32_TYPELESS, TEX_FORMAT_R16_TYPELESS),
                         [](const testing::TestParamInfo<TEXTURE_FORMAT>& info) {
                             return std::string{GetTextureFormatAttribs(info.param).Name};
                         });

} // namespace
