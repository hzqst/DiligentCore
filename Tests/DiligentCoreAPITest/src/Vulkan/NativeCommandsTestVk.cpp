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
#include <string>
#include <vector>

#include "Vulkan/TestingEnvironmentVk.hpp"

#include "DeviceContextVk.h"
#include "TextureVk.h"

#include "volk.h"

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

// These tests mix commands of the engine with native commands that are recorded into
// the command buffer returned by IDeviceContextVk::GetVkCommandBuffer().

namespace
{

class NativeCommandsTestVk : public ::testing::Test
{
protected:
    static constexpr Uint32         RTSize   = 64;
    static constexpr TEXTURE_FORMAT RTFormat = TEX_FORMAT_RGBA8_UNORM;

    using Pixel = std::array<Uint8, 4>;

    static constexpr float InitialColor[4] = {1.f, 0.f, 0.f, 1.f};
    static constexpr float ClearColor[4]   = {0.f, 0.f, 1.f, 1.f};
    static constexpr float DrawColor[4]    = {0.f, 1.f, 0.f, 1.f}; // The pixel shader writes the same color

    void SetUp() override
    {
        GPUTestingEnvironment* pEnv = GPUTestingEnvironment::GetInstance();

        m_pDevice = pEnv->GetDevice();
        if (!m_pDevice->GetDeviceInfo().IsVulkanDevice())
            GTEST_SKIP() << "This test is only for Vulkan device";

        m_pContext = RefCntAutoPtr<IDeviceContextVk>{pEnv->GetDeviceContext(), IID_DeviceContextVk};
        ASSERT_NE(m_pContext, nullptr);

        TextureDesc Desc;
        Desc.Name      = "Native commands test render target";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = RTSize;
        Desc.Height    = RTSize;
        Desc.Format    = RTFormat;
        Desc.BindFlags = BIND_RENDER_TARGET;
        m_pDevice->CreateTexture(Desc, nullptr, &m_pRenderTarget);
        ASSERT_NE(m_pRenderTarget, nullptr);

        Desc.Name = "Native commands test copy destination";
        m_pDevice->CreateTexture(Desc, nullptr, &m_pCopyDst);
        ASSERT_NE(m_pCopyDst, nullptr);

        // Submit the initial color, so that it is what the native commands read if they are recorded too early
        SetRenderTarget();
        m_pContext->ClearRenderTarget(GetRTV(), InitialColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        m_pContext->Flush();
        m_pContext->InvalidateState();

        // Make the initial color available to the render passes of the tests
        m_pContext->TransitionResourceState(StateTransitionDesc{m_pRenderTarget, RESOURCE_STATE_RENDER_TARGET, RESOURCE_STATE_RENDER_TARGET, STATE_TRANSITION_FLAG_UPDATE_STATE});
        m_pContext->TransitionResourceState(StateTransitionDesc{m_pCopyDst, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_COPY_DEST, STATE_TRANSITION_FLAG_UPDATE_STATE});
    }

    void TearDown() override
    {
        if (!m_pContext)
            return;

        // The context must not keep the objects of the test
        m_pContext->Flush();
        m_pContext->InvalidateState();
    }

    ITextureView* GetRTV() const
    {
        return m_pRenderTarget->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    }

    void SetRenderTarget()
    {
        ITextureView* pRTVs[] = {GetRTV()};
        m_pContext->SetRenderTargets(1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }

    RefCntAutoPtr<IPipelineState> CreatePSO(IRenderPass* pRenderPass = nullptr)
    {
        static constexpr char VSSource[] = R"(
float4 main(uint VertId : SV_VertexID) : SV_Position
{
    return float4(float2(VertId >> 1, VertId & 1) * 4.0 - 1.0, 0.0, 1.0);
}
)";
        static constexpr char PSSource[] = R"(
float4 main() : SV_Target
{
    return float4(0.0, 1.0, 0.0, 1.0);
}
)";

        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.EntryPoint     = "main";

        RefCntAutoPtr<IShader> pVS;
        ShaderCI.Desc   = {"Native commands test - VS", SHADER_TYPE_VERTEX, true};
        ShaderCI.Source = VSSource;
        m_pDevice->CreateShader(ShaderCI, &pVS);

        RefCntAutoPtr<IShader> pPS;
        ShaderCI.Desc   = {"Native commands test - PS", SHADER_TYPE_PIXEL, true};
        ShaderCI.Source = PSSource;
        m_pDevice->CreateShader(ShaderCI, &pPS);

        GraphicsPipelineStateCreateInfo PSOCreateInfo;
        PSOCreateInfo.PSODesc.Name = "Native commands test";
        PSOCreateInfo.pVS          = pVS;
        PSOCreateInfo.pPS          = pPS;

        GraphicsPipelineDesc& GraphicsPipeline        = PSOCreateInfo.GraphicsPipeline;
        GraphicsPipeline.PrimitiveTopology            = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        GraphicsPipeline.RasterizerDesc.CullMode      = CULL_MODE_NONE;
        GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
        GraphicsPipeline.pRenderPass                  = pRenderPass;
        if (pRenderPass == nullptr)
        {
            GraphicsPipeline.NumRenderTargets = 1;
            GraphicsPipeline.RTVFormats[0]    = RTFormat;
        }

        RefCntAutoPtr<IPipelineState> pPSO;
        m_pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
        return pPSO;
    }

    void Draw(IPipelineState* pPSO)
    {
        m_pContext->SetPipelineState(pPSO);
        m_pContext->Draw(DrawAttribs{3, DRAW_FLAG_VERIFY_ALL});
    }

    void DrawHalf(IPipelineState* pPSO, bool RightHalf)
    {
        Viewport VP{RTSize / 2, RTSize};
        VP.TopLeftX = RightHalf ? static_cast<float>(RTSize / 2) : 0.f;
        m_pContext->SetViewports(1, &VP, RTSize, RTSize);
        Draw(pPSO);
    }

    // Copies the render target, which must be in the transfer source layout, with a native command
    void NativeCopy(VkCommandBuffer vkCmdBuffer)
    {
        VkImageCopy Region{};
        Region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        Region.dstSubresource = Region.srcSubresource;
        Region.extent         = {RTSize, RTSize, 1};
        vkCmdCopyImage(vkCmdBuffer,
                       GetVkImage(m_pRenderTarget), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       GetVkImage(m_pCopyDst), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &Region);
    }

    // Same as above, but the render target is in the attachment layout before and after the copy
    void NativeCopyWithBarriers(VkCommandBuffer vkCmdBuffer)
    {
        VkImageMemoryBarrier Barrier{};
        Barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        Barrier.srcAccessMask       = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        Barrier.dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT;
        Barrier.oldLayout           = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        Barrier.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        Barrier.image               = GetVkImage(m_pRenderTarget);
        Barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(vkCmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &Barrier);

        NativeCopy(vkCmdBuffer);

        std::swap(Barrier.oldLayout, Barrier.newLayout);
        Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        Barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(vkCmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &Barrier);
    }

    // Submits the commands and checks the colors of the left and right halves of the texture
    void CheckColors(ITexture* pTexture, const float (&LeftColor)[4], const float (&RightColor)[4])
    {
        TextureDesc Desc    = pTexture->GetDesc();
        Desc.Name           = "Native commands test staging texture";
        Desc.Usage          = USAGE_STAGING;
        Desc.BindFlags      = BIND_NONE;
        Desc.CPUAccessFlags = CPU_ACCESS_READ;
        RefCntAutoPtr<ITexture> pStagingTexture;
        m_pDevice->CreateTexture(Desc, nullptr, &pStagingTexture);
        ASSERT_NE(pStagingTexture, nullptr);

        // Render targets must be unbound before the copy
        m_pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        m_pContext->CopyTexture(CopyTextureAttribs{pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                                   pStagingTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION});
        m_pContext->WaitForIdle();

        MappedTextureSubresource MappedData;
        m_pContext->MapTextureSubresource(pStagingTexture, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
        ASSERT_NE(MappedData.pData, nullptr);

        const Pixel ExpectedPixels[] = {ColorToPixel(LeftColor), ColorToPixel(RightColor)};
        Uint32      NumMismatches[2] = {};
        for (Uint32 y = 0; y < RTSize; ++y)
        {
            for (Uint32 x = 0; x < RTSize; ++x)
            {
                Pixel Actual;
                std::memcpy(Actual.data(), static_cast<const Uint8*>(MappedData.pData) + y * MappedData.Stride + x * sizeof(Pixel), sizeof(Pixel));
                const Uint32 Half = x < RTSize / 2 ? 0 : 1;
                if (Actual != ExpectedPixels[Half])
                    ++NumMismatches[Half];
            }
        }
        m_pContext->UnmapTextureSubresource(pStagingTexture, 0, 0);

        EXPECT_EQ(0u, NumMismatches[0]) << "in the left half";
        EXPECT_EQ(0u, NumMismatches[1]) << "in the right half";
    }

    // Resumes rendering after a native command that does not synchronize access to the render target
    void TestDrawAfterUnrelatedCommand(bool Invalidate)
    {
        RefCntAutoPtr<IPipelineState> pPSO = CreatePSO();
        ASSERT_NE(pPSO, nullptr);

        SetRenderTarget();
        m_pContext->ClearRenderTarget(GetRTV(), InitialColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        DrawHalf(pPSO, false);

        VkClearColorValue ClearValue{};
        std::memcpy(ClearValue.float32, ClearColor, sizeof(ClearColor));
        const VkImageSubresourceRange Range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(m_pContext->GetVkCommandBuffer(), GetVkImage(m_pCopyDst), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &ClearValue, 1, &Range);
        if (Invalidate)
        {
            m_pContext->InvalidateState();
            SetRenderTarget();
        }

        // The left half is lost if the first clear is repeated
        DrawHalf(pPSO, true);

        CheckColors(m_pCopyDst, ClearColor, ClearColor);
        CheckColors(m_pRenderTarget, DrawColor, DrawColor);
    }

    RefCntAutoPtr<IQuery> CreateQuery(QUERY_TYPE Type, const char* Name)
    {
        QueryDesc Desc;
        Desc.Name = Name;
        Desc.Type = Type;
        RefCntAutoPtr<IQuery> pQuery;
        m_pDevice->CreateQuery(Desc, &pQuery);
        return pQuery;
    }

    // Checks that the state of the command buffer is correct after an error related to queries:
    // GetVkCommandBuffer() must end the next render scope, or the native commands are not valid.
    void CheckNativeCopyAfterDraw(IPipelineState* pPSO)
    {
        SetRenderTarget();
        Draw(pPSO);
        NativeCopyWithBarriers(m_pContext->GetVkCommandBuffer());
        m_pContext->InvalidateState();
        CheckColors(m_pCopyDst, DrawColor, DrawColor);
    }

    void TestOcclusionQuery(bool GetCommandBuffer)
    {
        if (!m_pDevice->GetDeviceInfo().Features.OcclusionQueries)
            GTEST_SKIP() << "Occlusion queries are not supported by this device";

        RefCntAutoPtr<IPipelineState> pPSO = CreatePSO();
        ASSERT_NE(pPSO, nullptr);

        QueryDesc Desc;
        Desc.Name = "Native commands test query";
        Desc.Type = QUERY_TYPE_OCCLUSION;
        RefCntAutoPtr<IQuery> pQuery;
        m_pDevice->CreateQuery(Desc, &pQuery);
        ASSERT_NE(pQuery, nullptr);

        // The query starts inside the render scope that the first draw has begun
        SetRenderTarget();
        Draw(pPSO);
        m_pContext->BeginQuery(pQuery);
        Draw(pPSO);
        if (GetCommandBuffer)
        {
            // This must not end the scope, or the query would be invalid
            EXPECT_NE(m_pContext->GetVkCommandBuffer(), VkCommandBuffer{VK_NULL_HANDLE});
        }
        Draw(pPSO);
        m_pContext->EndQuery(pQuery);
        m_pContext->WaitForIdle();

        QueryDataOcclusion QueryData;
        ASSERT_TRUE(pQuery->GetData(&QueryData, sizeof(QueryData)));
        EXPECT_EQ(Uint64{RTSize} * RTSize * 2, QueryData.NumSamples);
    }

    // Every dispatch reads what the previous one has written, so there must be a barrier between them
    // although the resource stays in the unordered access state
    void TestBarrierBetweenWrites(bool UseTexture)
    {
        static constexpr Uint32 NumElements   = 64; // Must match the shader
        static constexpr Uint32 NumDispatches = 256;

        static constexpr char BufferSource[]  = R"(
RWByteAddressBuffer g_Data;
uint Load(uint Id)              { return g_Data.Load(Id * 4u); }
void Store(uint Id, uint Value) { g_Data.Store(Id * 4u, Value); }
)";
        static constexpr char TextureSource[] = R"(
RWTexture2D<uint /*format=r32ui*/> g_Data;
uint Load(uint Id)              { return g_Data[uint2(Id, 0u)]; }
void Store(uint Id, uint Value) { g_Data[uint2(Id, 0u)] = Value; }
)";
        static constexpr char MainSource[]    = R"(
[numthreads(64, 1, 1)]
void main(uint Id : SV_DispatchThreadID)
{
    uint Value = Load(Id);
    // Increase the time between the read and the write
    uint Hash = Value;
    for (uint i = 0u; i < 1024u; ++i)
        Hash = Hash * 1664525u + 1013904223u;
    Store(Id + 64u, Hash);
    Store(Id, Value + 1u);
}
)";
        const std::string     CSSource        = std::string{UseTexture ? TextureSource : BufferSource} + MainSource;

        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.EntryPoint     = "main";
        ShaderCI.Desc           = {"Native commands test - CS", SHADER_TYPE_COMPUTE, true};
        ShaderCI.Source         = CSSource.c_str();
        RefCntAutoPtr<IShader> pCS;
        m_pDevice->CreateShader(ShaderCI, &pCS);
        ASSERT_NE(pCS, nullptr);

        ComputePipelineStateCreateInfo PSOCreateInfo;
        PSOCreateInfo.PSODesc.Name                               = "Native commands compute test";
        PSOCreateInfo.PSODesc.PipelineType                       = PIPELINE_TYPE_COMPUTE;
        PSOCreateInfo.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
        PSOCreateInfo.pCS                                        = pCS;
        RefCntAutoPtr<IPipelineState> pPSO;
        m_pDevice->CreateComputePipelineState(PSOCreateInfo, &pPSO);
        ASSERT_NE(pPSO, nullptr);

        const std::vector<Uint32> InitialData(NumElements * 2);
        const Uint64              DataSize = InitialData.size() * sizeof(InitialData[0]);

        BufferDesc BuffDesc;
        BuffDesc.Name      = "Native commands test buffer";
        BuffDesc.Size      = DataSize;
        BuffDesc.BindFlags = BIND_UNORDERED_ACCESS;
        BuffDesc.Mode      = BUFFER_MODE_RAW;
        BufferData             BuffData{InitialData.data(), DataSize};
        RefCntAutoPtr<IBuffer> pBuffer;
        m_pDevice->CreateBuffer(BuffDesc, &BuffData, &pBuffer);
        ASSERT_NE(pBuffer, nullptr);

        TextureDesc TexDesc;
        TexDesc.Name      = "Native commands test texture";
        TexDesc.Type      = RESOURCE_DIM_TEX_2D;
        TexDesc.Width     = NumElements * 2;
        TexDesc.Height    = 1;
        TexDesc.Format    = TEX_FORMAT_R32_UINT;
        TexDesc.BindFlags = BIND_UNORDERED_ACCESS;
        TextureSubResData       SubresData{InitialData.data(), DataSize};
        TextureData             TexData{&SubresData, 1};
        RefCntAutoPtr<ITexture> pTexture;
        m_pDevice->CreateTexture(TexDesc, &TexData, &pTexture);
        ASSERT_NE(pTexture, nullptr);

        RefCntAutoPtr<IShaderResourceBinding> pSRB;
        pPSO->CreateShaderResourceBinding(&pSRB, true);
        ASSERT_NE(pSRB, nullptr);
        IDeviceObject* pUAV = UseTexture ?
            static_cast<IDeviceObject*>(pTexture->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS)) :
            static_cast<IDeviceObject*>(pBuffer->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
        pSRB->GetVariableByName(SHADER_TYPE_COMPUTE, "g_Data")->Set(pUAV);

        m_pContext->SetPipelineState(pPSO);
        m_pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        for (Uint32 i = 0; i < NumDispatches; ++i)
        {
            if (UseTexture)
                m_pContext->TransitionImageLayout(pTexture, VK_IMAGE_LAYOUT_GENERAL);
            else
                m_pContext->BufferMemoryBarrier(pBuffer, VK_ACCESS_SHADER_WRITE_BIT);
            m_pContext->DispatchCompute(DispatchComputeAttribs{1, 1, 1});
        }
        EXPECT_EQ(RESOURCE_STATE_UNORDERED_ACCESS, UseTexture ? pTexture->GetState() : pBuffer->GetState());

        std::vector<Uint32> Results(NumElements);
        if (UseTexture)
        {
            TexDesc.Name           = "Native commands test staging texture";
            TexDesc.Usage          = USAGE_STAGING;
            TexDesc.BindFlags      = BIND_NONE;
            TexDesc.CPUAccessFlags = CPU_ACCESS_READ;
            RefCntAutoPtr<ITexture> pStagingTexture;
            m_pDevice->CreateTexture(TexDesc, nullptr, &pStagingTexture);
            ASSERT_NE(pStagingTexture, nullptr);

            m_pContext->CopyTexture(CopyTextureAttribs{pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                                       pStagingTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION});
            m_pContext->WaitForIdle();

            MappedTextureSubresource MappedData;
            m_pContext->MapTextureSubresource(pStagingTexture, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
            ASSERT_NE(MappedData.pData, nullptr);
            std::memcpy(Results.data(), MappedData.pData, NumElements * sizeof(Uint32));
            m_pContext->UnmapTextureSubresource(pStagingTexture, 0, 0);
        }
        else
        {
            BuffDesc.Name           = "Native commands test staging buffer";
            BuffDesc.Usage          = USAGE_STAGING;
            BuffDesc.BindFlags      = BIND_NONE;
            BuffDesc.Mode           = BUFFER_MODE_UNDEFINED;
            BuffDesc.CPUAccessFlags = CPU_ACCESS_READ;
            RefCntAutoPtr<IBuffer> pStagingBuffer;
            m_pDevice->CreateBuffer(BuffDesc, nullptr, &pStagingBuffer);
            ASSERT_NE(pStagingBuffer, nullptr);

            m_pContext->CopyBuffer(pBuffer, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                   pStagingBuffer, 0, DataSize, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            m_pContext->WaitForIdle();

            PVoid pData = nullptr;
            m_pContext->MapBuffer(pStagingBuffer, MAP_READ, MAP_FLAG_DO_NOT_WAIT, pData);
            ASSERT_NE(pData, nullptr);
            std::memcpy(Results.data(), pData, NumElements * sizeof(Uint32));
            m_pContext->UnmapBuffer(pStagingBuffer, MAP_READ);
        }

        Uint32 NumMismatches = 0;
        for (Uint32 Value : Results)
        {
            if (Value != NumDispatches)
                ++NumMismatches;
        }
        EXPECT_EQ(0u, NumMismatches);
    }

private:
    static VkImage GetVkImage(ITexture* pTexture)
    {
        return ClassPtrCast<ITextureVk>(pTexture)->GetVkImage();
    }

    static Pixel ColorToPixel(const float (&Color)[4])
    {
        Pixel Res{};
        for (size_t i = 0; i < Res.size(); ++i)
            Res[i] = static_cast<Uint8>(Color[i] * 255.f);
        return Res;
    }

protected:
    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    IRenderDevice*                  m_pDevice = nullptr;
    RefCntAutoPtr<IDeviceContextVk> m_pContext;

    RefCntAutoPtr<ITexture> m_pRenderTarget;
    RefCntAutoPtr<ITexture> m_pCopyDst;
};

constexpr float NativeCommandsTestVk::InitialColor[4];
constexpr float NativeCommandsTestVk::ClearColor[4];
constexpr float NativeCommandsTestVk::DrawColor[4];

TEST_F(NativeCommandsTestVk, CopyAfterClear)
{
    SetRenderTarget();
    m_pContext->ClearRenderTarget(GetRTV(), ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    NativeCopyWithBarriers(m_pContext->GetVkCommandBuffer());
    m_pContext->InvalidateState();

    CheckColors(m_pCopyDst, ClearColor, ClearColor);
}

TEST_F(NativeCommandsTestVk, TransitionLayoutAfterClear)
{
    SetRenderTarget();
    m_pContext->ClearRenderTarget(GetRTV(), ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    m_pContext->TransitionImageLayout(m_pRenderTarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    NativeCopy(m_pContext->GetVkCommandBuffer());
    m_pContext->InvalidateState();

    CheckColors(m_pCopyDst, ClearColor, ClearColor);
}

TEST_F(NativeCommandsTestVk, CopyAfterDraw)
{
    RefCntAutoPtr<IPipelineState> pPSO = CreatePSO();
    ASSERT_NE(pPSO, nullptr);

    SetRenderTarget();
    Draw(pPSO);

    NativeCopyWithBarriers(m_pContext->GetVkCommandBuffer());
    m_pContext->InvalidateState();

    CheckColors(m_pCopyDst, DrawColor, DrawColor);
}

// The copy does not change any state, so the engine can continue without InvalidateState()
TEST_F(NativeCommandsTestVk, DrawAfterCopy)
{
    RefCntAutoPtr<IPipelineState> pPSO = CreatePSO();
    ASSERT_NE(pPSO, nullptr);

    SetRenderTarget();
    m_pContext->ClearRenderTarget(GetRTV(), ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawHalf(pPSO, false);

    NativeCopyWithBarriers(m_pContext->GetVkCommandBuffer());

    // The left half is lost if the clear is repeated
    DrawHalf(pPSO, true);

    CheckColors(m_pCopyDst, DrawColor, ClearColor);
    CheckColors(m_pRenderTarget, DrawColor, DrawColor);
}

TEST_F(NativeCommandsTestVk, DrawAfterUnrelatedCommand)
{
    TestDrawAfterUnrelatedCommand(false);
}

TEST_F(NativeCommandsTestVk, DrawAfterUnrelatedCommandAndInvalidation)
{
    TestDrawAfterUnrelatedCommand(true);
}

TEST_F(NativeCommandsTestVk, InsideRenderPass)
{
    RenderPassAttachmentDesc Attachment;
    Attachment.Format       = RTFormat;
    Attachment.InitialState = RESOURCE_STATE_RENDER_TARGET;
    Attachment.FinalState   = RESOURCE_STATE_RENDER_TARGET;
    Attachment.LoadOp       = ATTACHMENT_LOAD_OP_LOAD;
    Attachment.StoreOp      = ATTACHMENT_STORE_OP_STORE;

    AttachmentReference RTAttachmentRef{0, RESOURCE_STATE_RENDER_TARGET};
    SubpassDesc         Subpass;
    Subpass.RenderTargetAttachmentCount = 1;
    Subpass.pRenderTargetAttachments    = &RTAttachmentRef;

    RenderPassDesc RPDesc;
    RPDesc.Name            = "Native commands test render pass";
    RPDesc.AttachmentCount = 1;
    RPDesc.pAttachments    = &Attachment;
    RPDesc.SubpassCount    = 1;
    RPDesc.pSubpasses      = &Subpass;
    RefCntAutoPtr<IRenderPass> pRenderPass;
    m_pDevice->CreateRenderPass(RPDesc, &pRenderPass);
    ASSERT_NE(pRenderPass, nullptr);

    ITextureView*   pAttachments[] = {GetRTV()};
    FramebufferDesc FBDesc;
    FBDesc.Name            = "Native commands test framebuffer";
    FBDesc.pRenderPass     = pRenderPass;
    FBDesc.AttachmentCount = 1;
    FBDesc.ppAttachments   = pAttachments;
    RefCntAutoPtr<IFramebuffer> pFramebuffer;
    m_pDevice->CreateFramebuffer(FBDesc, &pFramebuffer);
    ASSERT_NE(pFramebuffer, nullptr);

    RefCntAutoPtr<IPipelineState> pPSO = CreatePSO(pRenderPass);
    ASSERT_NE(pPSO, nullptr);

    BeginRenderPassAttribs RPBeginInfo;
    RPBeginInfo.pRenderPass         = pRenderPass;
    RPBeginInfo.pFramebuffer        = pFramebuffer;
    RPBeginInfo.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    m_pContext->BeginRenderPass(RPBeginInfo);

    Draw(pPSO);

    // This command is only valid if the render pass is still active
    VkClearAttachment ClearAttachment{};
    ClearAttachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    std::memcpy(ClearAttachment.clearValue.color.float32, ClearColor, sizeof(ClearColor));
    const VkClearRect ClearRect{{{0, 0}, {RTSize, RTSize}}, 0, 1};
    vkCmdClearAttachments(m_pContext->GetVkCommandBuffer(), 1, &ClearAttachment, 1, &ClearRect);

    DrawHalf(pPSO, true);

    m_pContext->EndRenderPass();

    CheckColors(m_pRenderTarget, ClearColor, DrawColor);
}

TEST_F(NativeCommandsTestVk, QueryInsideRenderScope)
{
    TestOcclusionQuery(false);
}

TEST_F(NativeCommandsTestVk, GetCommandBufferInsideQuery)
{
    TestOcclusionQuery(true);
}

// A transition must end the render scope, so a query that was started inside it becomes invalid
TEST_F(NativeCommandsTestVk, TransitionInsideQuery)
{
    if (!m_pDevice->GetDeviceInfo().Features.OcclusionQueries)
        GTEST_SKIP() << "Occlusion queries are not supported by this device";

    RefCntAutoPtr<IPipelineState> pPSO = CreatePSO();
    ASSERT_NE(pPSO, nullptr);
    RefCntAutoPtr<IQuery> pQuery = CreateQuery(QUERY_TYPE_OCCLUSION, "Native commands test query");
    ASSERT_NE(pQuery, nullptr);

    SetRenderTarget();
    Draw(pPSO);
    m_pContext->BeginQuery(pQuery);
    Draw(pPSO);
    {
        // The errors are listed in reverse order. The last two are reported by the validation layers.
        TestingEnvironment::ErrorScope ExpectedErrors{
            "vkCmdEndQuery",
            "vkCmdEndRender",
            "Image layout transition ends the render pass",
        };
        m_pContext->TransitionResourceState(StateTransitionDesc{m_pCopyDst, RESOURCE_STATE_COPY_DEST, RESOURCE_STATE_COPY_DEST, STATE_TRANSITION_FLAG_UPDATE_STATE});
        m_pContext->EndQuery(pQuery);
    }

    CheckNativeCopyAfterDraw(pPSO);
}

// Ending a query that was started outside of the render scope ends the scope
TEST_F(NativeCommandsTestVk, EndOuterQueryInsideQuery)
{
    const DeviceFeatures& Features = m_pDevice->GetDeviceInfo().Features;
    if (!Features.OcclusionQueries || !Features.PipelineStatisticsQueries)
        GTEST_SKIP() << "Occlusion or pipeline statistics queries are not supported by this device";

    RefCntAutoPtr<IPipelineState> pPSO = CreatePSO();
    ASSERT_NE(pPSO, nullptr);
    RefCntAutoPtr<IQuery> pOuterQuery = CreateQuery(QUERY_TYPE_PIPELINE_STATISTICS, "Native commands test outer query");
    ASSERT_NE(pOuterQuery, nullptr);
    RefCntAutoPtr<IQuery> pInnerQuery = CreateQuery(QUERY_TYPE_OCCLUSION, "Native commands test inner query");
    ASSERT_NE(pInnerQuery, nullptr);

    SetRenderTarget();
    m_pContext->BeginQuery(pOuterQuery);
    Draw(pPSO);
    m_pContext->BeginQuery(pInnerQuery);
    Draw(pPSO);
    {
        // The errors are listed in reverse order. The last two are reported by the validation layers.
        TestingEnvironment::ErrorScope ExpectedErrors{
            "vkCmdEndQuery",
            "vkCmdEndRender",
            "EndQuery ends the render pass",
        };
        m_pContext->EndQuery(pOuterQuery);
        m_pContext->EndQuery(pInnerQuery);
    }

    CheckNativeCopyAfterDraw(pPSO);
}

// Both occlusion query types use the same Vulkan type and can't be active at the same time
TEST_F(NativeCommandsTestVk, OverlappingOcclusionQueries)
{
    const DeviceFeatures& Features = m_pDevice->GetDeviceInfo().Features;
    if (!Features.OcclusionQueries || !Features.BinaryOcclusionQueries)
        GTEST_SKIP() << "Occlusion or binary occlusion queries are not supported by this device";

    RefCntAutoPtr<IPipelineState> pPSO = CreatePSO();
    ASSERT_NE(pPSO, nullptr);
    RefCntAutoPtr<IQuery> pQuery = CreateQuery(QUERY_TYPE_OCCLUSION, "Native commands test occlusion query");
    ASSERT_NE(pQuery, nullptr);
    RefCntAutoPtr<IQuery> pBinaryQuery = CreateQuery(QUERY_TYPE_BINARY_OCCLUSION, "Native commands test binary query");
    ASSERT_NE(pBinaryQuery, nullptr);

    SetRenderTarget();
    m_pContext->BeginQuery(pQuery);
    {
        TestingEnvironment::ErrorScope ExpectedErrors{"Unable to begin query 'Native commands test binary query'"};
        m_pContext->BeginQuery(pBinaryQuery);
    }
    Draw(pPSO);
    {
        // This must not end the first query
        TestingEnvironment::ErrorScope ExpectedErrors{"Unable to end query 'Native commands test binary query'"};
        m_pContext->EndQuery(pBinaryQuery);
    }
    Draw(pPSO);
    m_pContext->EndQuery(pQuery);

    // The rejected query can be used again
    m_pContext->BeginQuery(pBinaryQuery);
    Draw(pPSO);
    m_pContext->EndQuery(pBinaryQuery);
    m_pContext->WaitForIdle();

    QueryDataOcclusion QueryData;
    ASSERT_TRUE(pQuery->GetData(&QueryData, sizeof(QueryData)));
    EXPECT_EQ(Uint64{RTSize} * RTSize * 2, QueryData.NumSamples);

    QueryDataBinaryOcclusion BinaryQueryData;
    ASSERT_TRUE(pBinaryQuery->GetData(&BinaryQueryData, sizeof(BinaryQueryData)));
    EXPECT_TRUE(BinaryQueryData.AnySamplePassed);
}

TEST_F(NativeCommandsTestVk, BufferMemoryBarrierBetweenWrites)
{
    TestBarrierBetweenWrites(false);
}

TEST_F(NativeCommandsTestVk, TransitionImageLayoutBetweenWrites)
{
    TestBarrierBetweenWrites(true);
}

} // namespace
