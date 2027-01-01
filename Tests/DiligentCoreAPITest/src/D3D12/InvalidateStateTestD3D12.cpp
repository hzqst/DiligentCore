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
#include <functional>
#include <vector>

#include "D3D12/TestingEnvironmentD3D12.hpp"

#include "DeviceContextD3D12.h"
#include "PipelineStateD3D12.h"

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

// These tests change states with native commands in the command list of the engine and
// check that IDeviceContext::InvalidateState() makes the engine set its states again.

namespace
{

constexpr Uint32         RTSize   = 64;
constexpr TEXTURE_FORMAT RTFormat = TEX_FORMAT_RGBA8_UNORM;

using Pixel = std::array<Uint8, 4>;

constexpr Pixel Green{0, 255, 0, 255};

const char* FullScreenVS = R"(
float4 main(uint VertId : SV_VertexID) : SV_Position
{
    return float4(float2(VertId >> 1, VertId & 1) * 4.0 - 1.0, 0.0, 1.0);
}
)";

const char* TexturePS = R"(
Texture2D<float4> g_Texture;
float4 main() : SV_Target
{
    return g_Texture.Load(int3(0, 0, 0));
}
)";

const char* RedPS = R"(
float4 main() : SV_Target
{
    return float4(1.0, 0.0, 0.0, 1.0);
}
)";

// Neighboring pixels only get different colors if they are shaded individually
const char* PixelParityPS = R"(
float4 main(float4 Pos : SV_Position) : SV_Target
{
    uint2 Coord = uint2(Pos.xy);
    return float4(Coord.x & 1u, Coord.y & 1u, 0.0, 1.0);
}
)";

// Same as above, but for a pipeline without render targets
const char* PixelParityUAVPS = R"(
RWTexture2D<unorm float4> g_Output;
void main(float4 Pos : SV_Position)
{
    uint2 Coord = uint2(Pos.xy);
    g_Output[Coord] = float4(Coord.x & 1u, Coord.y & 1u, 0.0, 1.0);
}
)";

const char* AccumulateCS = R"(
StructuredBuffer<uint4>   g_Input;
RWStructuredBuffer<uint4> g_Output;
[numthreads(1, 1, 1)]
void main()
{
    g_Output[0] += g_Input[0];
}
)";

const char* OverwriteCS = R"(
RWStructuredBuffer<uint4> g_Output;
[numthreads(1, 1, 1)]
void main()
{
    g_Output[0] = uint4(0u, 0u, 0u, 0u);
}
)";

RefCntAutoPtr<IShader> CreateTestShader(IRenderDevice* pDevice, const char* Name, const char* Source, SHADER_TYPE Type)
{
    ShaderCreateInfo ShaderCI;
    ShaderCI.SourceLanguage  = SHADER_SOURCE_LANGUAGE_HLSL;
    ShaderCI.Desc.Name       = Name;
    ShaderCI.Desc.ShaderType = Type;
    ShaderCI.EntryPoint      = "main";
    ShaderCI.Source          = Source;

    RefCntAutoPtr<IShader> pShader;
    pDevice->CreateShader(ShaderCI, &pShader);
    return pShader;
}

RefCntAutoPtr<IPipelineState> CreateGraphicsPSO(IRenderDevice*              pDevice,
                                                const char*                 Name,
                                                const char*                 PSSource,
                                                PIPELINE_SHADING_RATE_FLAGS ShadingRateFlags = PIPELINE_SHADING_RATE_FLAG_NONE,
                                                IRenderPass*                pRenderPass      = nullptr,
                                                Uint32                      NumRenderTargets = 1)
{
    RefCntAutoPtr<IShader> pVS = CreateTestShader(pDevice, "Invalidate state test VS", FullScreenVS, SHADER_TYPE_VERTEX);
    RefCntAutoPtr<IShader> pPS = CreateTestShader(pDevice, Name, PSSource, SHADER_TYPE_PIXEL);

    GraphicsPipelineStateCreateInfo PSOCreateInfo;
    PSOCreateInfo.PSODesc.Name                               = Name;
    PSOCreateInfo.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;

    GraphicsPipelineDesc& GraphicsPipeline        = PSOCreateInfo.GraphicsPipeline;
    GraphicsPipeline.PrimitiveTopology            = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    GraphicsPipeline.RasterizerDesc.CullMode      = CULL_MODE_NONE;
    GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    GraphicsPipeline.ShadingRateFlags             = ShadingRateFlags;
    GraphicsPipeline.pRenderPass                  = pRenderPass;
    if (pRenderPass == nullptr)
    {
        GraphicsPipeline.NumRenderTargets = static_cast<Uint8>(NumRenderTargets);
        if (NumRenderTargets > 0)
            GraphicsPipeline.RTVFormats[0] = RTFormat;
    }
    PSOCreateInfo.pVS = pVS;
    PSOCreateInfo.pPS = pPS;

    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateGraphicsPipelineState(PSOCreateInfo, &pPSO);
    return pPSO;
}

RefCntAutoPtr<IPipelineState> CreateComputePSO(IRenderDevice* pDevice, const char* Name, const char* Source)
{
    RefCntAutoPtr<IShader> pCS = CreateTestShader(pDevice, Name, Source, SHADER_TYPE_COMPUTE);

    ComputePipelineStateCreateInfo PSOCreateInfo;
    PSOCreateInfo.PSODesc.Name                               = Name;
    PSOCreateInfo.PSODesc.PipelineType                       = PIPELINE_TYPE_COMPUTE;
    PSOCreateInfo.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
    PSOCreateInfo.pCS                                        = pCS;

    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateComputePipelineState(PSOCreateInfo, &pPSO);
    return pPSO;
}

RefCntAutoPtr<ITexture> CreateRenderTarget(IRenderDevice* pDevice, Diligent::BIND_FLAGS ExtraBindFlags = BIND_NONE)
{
    TextureDesc Desc;
    Desc.Name      = "Invalidate state test render target";
    Desc.Type      = RESOURCE_DIM_TEX_2D;
    Desc.Width     = RTSize;
    Desc.Height    = RTSize;
    Desc.Format    = RTFormat;
    Desc.BindFlags = BIND_RENDER_TARGET | ExtraBindFlags;

    RefCntAutoPtr<ITexture> pRenderTarget;
    pDevice->CreateTexture(Desc, nullptr, &pRenderTarget);
    return pRenderTarget;
}

// Submits the commands and returns the pixels of the render target
std::vector<Pixel> ReadRenderTarget(IRenderDevice* pDevice, IDeviceContext* pContext, ITexture* pRenderTarget)
{
    TextureDesc Desc    = pRenderTarget->GetDesc();
    Desc.Name           = "Invalidate state test staging texture";
    Desc.Usage          = USAGE_STAGING;
    Desc.BindFlags      = BIND_NONE;
    Desc.CPUAccessFlags = CPU_ACCESS_READ;
    RefCntAutoPtr<ITexture> pStagingTexture;
    pDevice->CreateTexture(Desc, nullptr, &pStagingTexture);
    if (!pStagingTexture)
        return {};

    // Render targets must be unbound before the copy
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs CopyAttribs{pRenderTarget, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                   pStagingTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    pContext->CopyTexture(CopyAttribs);
    pContext->WaitForIdle();

    MappedTextureSubresource MappedData;
    pContext->MapTextureSubresource(pStagingTexture, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
    if (MappedData.pData == nullptr)
        return {};

    std::vector<Pixel> Pixels(size_t{RTSize} * size_t{RTSize});
    for (Uint32 y = 0; y < RTSize; ++y)
        std::memcpy(&Pixels[size_t{y} * RTSize], static_cast<const Uint8*>(MappedData.pData) + y * MappedData.Stride, RTSize * sizeof(Pixel));
    pContext->UnmapTextureSubresource(pStagingTexture, 0, 0);
    return Pixels;
}

template <typename GetExpectedPixelType>
void CheckPixels(const std::vector<Pixel>& Pixels, GetExpectedPixelType&& GetExpectedPixel)
{
    ASSERT_EQ(size_t{RTSize} * size_t{RTSize}, Pixels.size());

    Uint32 NumMismatches = 0;
    for (Uint32 y = 0; y < RTSize; ++y)
    {
        for (Uint32 x = 0; x < RTSize; ++x)
        {
            if (Pixels[size_t{y} * RTSize + x] != GetExpectedPixel(x, y))
                ++NumMismatches;
        }
    }
    EXPECT_EQ(0u, NumMismatches);
}

void CheckFullShadingRate(const std::vector<Pixel>& Pixels)
{
    CheckPixels(Pixels, [](Uint32 x, Uint32 y) {
        return Pixel{static_cast<Uint8>((x & 1u) * 255u), static_cast<Uint8>((y & 1u) * 255u), 0, 255};
    });
}

// Checks that all pixels were drawn and that every 2x2 block was shaded once
void CheckCoarseShadingRate(const std::vector<Pixel>& Pixels)
{
    CheckPixels(Pixels, [&](Uint32 x, Uint32 y) {
        Pixel Expected = Pixels[size_t{y & ~1u} * RTSize + (x & ~1u)];
        Expected[3]    = 255;
        return Expected;
    });
}

void SetRenderTarget(IDeviceContext* pContext, ITexture* pRenderTarget, ITextureView* pShadingRateMap = nullptr)
{
    ITextureView* pRTVs[] = {pRenderTarget->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};

    SetRenderTargetsAttribs RTAttribs;
    RTAttribs.NumRenderTargets    = 1;
    RTAttribs.ppRenderTargets     = pRTVs;
    RTAttribs.pShadingRateMap     = pShadingRateMap;
    RTAttribs.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    pContext->SetRenderTargetsExt(RTAttribs);

    constexpr float ClearColor[] = {0.f, 0.f, 0.f, 0.f};
    pContext->ClearRenderTarget(pRTVs[0], ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

void Draw(IDeviceContext* pContext, IPipelineState* pPSO, IShaderResourceBinding* pSRB = nullptr)
{
    pContext->SetPipelineState(pPSO);
    if (pSRB != nullptr)
        pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->Draw(DrawAttribs{3, DRAW_FLAG_VERIFY_ALL});
}

ID3D12GraphicsCommandList* GetNativeCommandList(IDeviceContext* pContext)
{
    return ClassPtrCast<IDeviceContextD3D12>(pContext)->GetD3D12CommandList();
}

ID3D12PipelineState* GetNativePSO(IPipelineState* pPSO)
{
    return ClassPtrCast<IPipelineStateD3D12>(pPSO)->GetD3D12PipelineState();
}

ID3D12RootSignature* GetNativeRootSignature(IPipelineState* pPSO)
{
    return ClassPtrCast<IPipelineStateD3D12>(pPSO)->GetD3D12RootSignature();
}

CComPtr<ID3D12DescriptorHeap> CreateNativeDescriptorHeap()
{
    D3D12_DESCRIPTOR_HEAP_DESC HeapDesc{};
    HeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    HeapDesc.NumDescriptors = 1;
    HeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    CComPtr<ID3D12DescriptorHeap> pHeap;
    TestingEnvironmentD3D12::GetInstance()->GetD3D12Device()->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&pHeap));
    return pHeap;
}

// Receives the native command list and a pipeline that differs from the one set through the engine
using ChangeNativeStateType = std::function<void(ID3D12GraphicsCommandList*, IPipelineState*)>;

class InvalidateStateTestD3D12 : public ::testing::Test
{
protected:
    void SetUp() override
    {
        GPUTestingEnvironment* pEnv = GPUTestingEnvironment::GetInstance();
        if (pEnv->GetDevice()->GetDeviceInfo().Type != RENDER_DEVICE_TYPE_D3D12)
            GTEST_SKIP() << "This test is specific to Direct3D12";

        m_pDevice  = pEnv->GetDevice();
        m_pContext = pEnv->GetDeviceContext();

        // Only available when the debug layer is enabled
        TestingEnvironmentD3D12::GetInstance()->GetD3D12Device()->QueryInterface(IID_PPV_ARGS(&m_pInfoQueue));
        if (m_pInfoQueue)
            m_pInfoQueue->ClearStoredMessages();
    }

    void TearDown() override
    {
        if (m_pDevice == nullptr)
            return;

        CheckDebugLayerErrors();
        GPUTestingEnvironment::GetInstance()->Reset();
    }

    // Drivers may tolerate a wrong root signature or descriptor heap, but the debug layer does not
    void CheckDebugLayerErrors()
    {
        if (!m_pInfoQueue)
            return;

        const UINT64 NumMessages = m_pInfoQueue->GetNumStoredMessagesAllowedByRetrievalFilter();
        for (UINT64 i = 0; i < NumMessages; ++i)
        {
            SIZE_T MessageSize = 0;
            m_pInfoQueue->GetMessage(i, nullptr, &MessageSize);
            std::vector<Uint8> MessageData(MessageSize);
            D3D12_MESSAGE*     pMessage = reinterpret_cast<D3D12_MESSAGE*>(MessageData.data());
            if (MessageSize == 0 || FAILED(m_pInfoQueue->GetMessage(i, pMessage, &MessageSize)))
                continue;
            if (pMessage->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION || pMessage->Severity == D3D12_MESSAGE_SEVERITY_ERROR)
                ADD_FAILURE() << "D3D12 debug layer error: " << pMessage->pDescription;
        }
    }

    void TestGraphics(const ChangeNativeStateType& ChangeNativeState);
    void TestCompute(const ChangeNativeStateType& ChangeNativeState);

    // Draws without render targets and depth buffer. The pixel shader writes to the output texture.
    void DrawWithoutTargets(ITexture* pOutput, PIPELINE_SHADING_RATE_FLAGS ShadingRateFlags = PIPELINE_SHADING_RATE_FLAG_NONE);

    enum class OLD_TARGET
    {
        OUTPUT, // The output texture itself
        MULTISAMPLED,
        DEPTH
    };
    void TestNoTargets(OLD_TARGET OldTarget, bool InvalidateState);

    IRenderDevice*  m_pDevice  = nullptr;
    IDeviceContext* m_pContext = nullptr;

    CComPtr<ID3D12InfoQueue> m_pInfoQueue;
};

void InvalidateStateTestD3D12::TestGraphics(const ChangeNativeStateType& ChangeNativeState)
{
    RefCntAutoPtr<IPipelineState> pPSO      = CreateGraphicsPSO(m_pDevice, "Invalidate state test - texture", TexturePS);
    RefCntAutoPtr<IPipelineState> pOtherPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - red", RedPS);
    ASSERT_NE(nullptr, pPSO);
    ASSERT_NE(nullptr, pOtherPSO);

    RefCntAutoPtr<ITexture> pTexture = GPUTestingEnvironment::GetInstance()->CreateTexture(
        "Invalidate state test texture", TEX_FORMAT_RGBA8_UNORM, BIND_SHADER_RESOURCE, 1, 1, Green.data());
    ASSERT_NE(nullptr, pTexture);

    RefCntAutoPtr<IShaderResourceBinding> pSRB;
    pPSO->CreateShaderResourceBinding(&pSRB, true);
    ASSERT_NE(nullptr, pSRB);
    pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_Texture")->Set(pTexture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));

    RefCntAutoPtr<ITexture> pRenderTarget = CreateRenderTarget(m_pDevice);
    ASSERT_NE(nullptr, pRenderTarget);

    SetRenderTarget(m_pContext, pRenderTarget);
    Draw(m_pContext, pPSO, pSRB);

    ChangeNativeState(GetNativeCommandList(m_pContext), pOtherPSO);
    m_pContext->InvalidateState();

    // Note that this clears the render target
    SetRenderTarget(m_pContext, pRenderTarget);
    Draw(m_pContext, pPSO, pSRB);

    CheckPixels(ReadRenderTarget(m_pDevice, m_pContext, pRenderTarget), [](Uint32, Uint32) { return Green; });
}

void InvalidateStateTestD3D12::TestCompute(const ChangeNativeStateType& ChangeNativeState)
{
    using DataType = std::array<Uint32, 4>;
    constexpr DataType Input{1, 20, 300, 4000};
    constexpr DataType Zero{};

    RefCntAutoPtr<IPipelineState> pPSO      = CreateComputePSO(m_pDevice, "Invalidate state test - accumulate", AccumulateCS);
    RefCntAutoPtr<IPipelineState> pOtherPSO = CreateComputePSO(m_pDevice, "Invalidate state test - overwrite", OverwriteCS);
    ASSERT_NE(nullptr, pPSO);
    ASSERT_NE(nullptr, pOtherPSO);

    BufferDesc Desc;
    Desc.Name              = "Invalidate state test input";
    Desc.Size              = sizeof(DataType);
    Desc.BindFlags         = BIND_SHADER_RESOURCE;
    Desc.Mode              = BUFFER_MODE_STRUCTURED;
    Desc.ElementByteStride = sizeof(DataType);
    BufferData             InputData{Input.data(), sizeof(Input)};
    RefCntAutoPtr<IBuffer> pInput;
    m_pDevice->CreateBuffer(Desc, &InputData, &pInput);
    ASSERT_NE(nullptr, pInput);

    Desc.Name      = "Invalidate state test output";
    Desc.BindFlags = BIND_UNORDERED_ACCESS;
    BufferData             OutputData{Zero.data(), sizeof(Zero)};
    RefCntAutoPtr<IBuffer> pOutput;
    m_pDevice->CreateBuffer(Desc, &OutputData, &pOutput);
    ASSERT_NE(nullptr, pOutput);

    BufferDesc ReadbackDesc;
    ReadbackDesc.Name           = "Invalidate state test readback";
    ReadbackDesc.Size           = sizeof(DataType);
    ReadbackDesc.Usage          = USAGE_STAGING;
    ReadbackDesc.CPUAccessFlags = CPU_ACCESS_READ;
    RefCntAutoPtr<IBuffer> pReadback;
    m_pDevice->CreateBuffer(ReadbackDesc, nullptr, &pReadback);
    ASSERT_NE(nullptr, pReadback);

    RefCntAutoPtr<IShaderResourceBinding> pSRB;
    pPSO->CreateShaderResourceBinding(&pSRB, true);
    ASSERT_NE(nullptr, pSRB);
    pSRB->GetVariableByName(SHADER_TYPE_COMPUTE, "g_Input")->Set(pInput->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
    pSRB->GetVariableByName(SHADER_TYPE_COMPUTE, "g_Output")->Set(pOutput->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));

    auto Dispatch = [&]() {
        m_pContext->SetPipelineState(pPSO);
        m_pContext->CommitShaderResources(pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        m_pContext->DispatchCompute(DispatchComputeAttribs{1, 1, 1});
    };

    Dispatch();
    ChangeNativeState(GetNativeCommandList(m_pContext), pOtherPSO);
    m_pContext->InvalidateState();
    Dispatch();

    m_pContext->CopyBuffer(pOutput, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                           pReadback, 0, sizeof(DataType), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    m_pContext->WaitForIdle();

    void* pData = nullptr;
    m_pContext->MapBuffer(pReadback, MAP_READ, MAP_FLAG_DO_NOT_WAIT, pData);
    ASSERT_NE(nullptr, pData);
    DataType Actual{};
    std::memcpy(Actual.data(), pData, sizeof(Actual));
    m_pContext->UnmapBuffer(pReadback, MAP_READ);

    const DataType Expected{Input[0] * 2, Input[1] * 2, Input[2] * 2, Input[3] * 2};
    EXPECT_EQ(Expected, Actual);
}

TEST_F(InvalidateStateTestD3D12, GraphicsPipeline)
{
    TestGraphics([](ID3D12GraphicsCommandList* pCmdList, IPipelineState* pOtherPSO) {
        pCmdList->SetPipelineState(GetNativePSO(pOtherPSO));
    });
}

TEST_F(InvalidateStateTestD3D12, GraphicsRootSignature)
{
    if (!m_pInfoQueue)
        GTEST_SKIP() << "This test requires the D3D12 debug layer";

    TestGraphics([](ID3D12GraphicsCommandList* pCmdList, IPipelineState* pOtherPSO) {
        pCmdList->SetGraphicsRootSignature(GetNativeRootSignature(pOtherPSO));
    });
}

TEST_F(InvalidateStateTestD3D12, GraphicsDescriptorHeaps)
{
    if (!m_pInfoQueue)
        GTEST_SKIP() << "This test requires the D3D12 debug layer";

    CComPtr<ID3D12DescriptorHeap> pHeap = CreateNativeDescriptorHeap();
    ASSERT_NE(nullptr, pHeap.p);
    TestGraphics([&](ID3D12GraphicsCommandList* pCmdList, IPipelineState*) {
        pCmdList->SetDescriptorHeaps(1, &pHeap.p);
    });
}

TEST_F(InvalidateStateTestD3D12, PrimitiveTopology)
{
    TestGraphics([](ID3D12GraphicsCommandList* pCmdList, IPipelineState*) {
        pCmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
    });
}

TEST_F(InvalidateStateTestD3D12, ComputePipeline)
{
    TestCompute([](ID3D12GraphicsCommandList* pCmdList, IPipelineState* pOtherPSO) {
        pCmdList->SetPipelineState(GetNativePSO(pOtherPSO));
    });
}

TEST_F(InvalidateStateTestD3D12, ComputeRootSignature)
{
    if (!m_pInfoQueue)
        GTEST_SKIP() << "This test requires the D3D12 debug layer";

    TestCompute([](ID3D12GraphicsCommandList* pCmdList, IPipelineState* pOtherPSO) {
        pCmdList->SetComputeRootSignature(GetNativeRootSignature(pOtherPSO));
    });
}

TEST_F(InvalidateStateTestD3D12, ComputeDescriptorHeaps)
{
    if (!m_pInfoQueue)
        GTEST_SKIP() << "This test requires the D3D12 debug layer";

    CComPtr<ID3D12DescriptorHeap> pHeap = CreateNativeDescriptorHeap();
    ASSERT_NE(nullptr, pHeap.p);
    TestCompute([&](ID3D12GraphicsCommandList* pCmdList, IPipelineState*) {
        pCmdList->SetDescriptorHeaps(1, &pHeap.p);
    });
}

void InvalidateStateTestD3D12::DrawWithoutTargets(ITexture* pOutput, PIPELINE_SHADING_RATE_FLAGS ShadingRateFlags)
{
    RefCntAutoPtr<IPipelineState> pPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - no targets", PixelParityUAVPS, ShadingRateFlags, nullptr, 0);
    ASSERT_NE(nullptr, pPSO);

    RefCntAutoPtr<IShaderResourceBinding> pSRB;
    pPSO->CreateShaderResourceBinding(&pSRB, true);
    ASSERT_NE(nullptr, pSRB);
    pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_Output")->Set(pOutput->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));

    // The viewport can't be derived from the render targets
    const Viewport VP{static_cast<float>(RTSize), static_cast<float>(RTSize)};
    m_pContext->SetViewports(1, &VP, RTSize, RTSize);
    Draw(m_pContext, pPSO, pSRB);
}

void InvalidateStateTestD3D12::TestNoTargets(OLD_TARGET OldTarget, bool InvalidateState)
{
    if (!m_pInfoQueue)
        GTEST_SKIP() << "This test requires the D3D12 debug layer";

    RefCntAutoPtr<ITexture> pOutput = CreateRenderTarget(m_pDevice, BIND_UNORDERED_ACCESS);
    ASSERT_NE(nullptr, pOutput);
    // Note that this clears the output
    SetRenderTarget(m_pContext, pOutput);

    RefCntAutoPtr<ITexture> pOldTarget;
    if (OldTarget != OLD_TARGET::OUTPUT)
    {
        const bool IsDepth = OldTarget == OLD_TARGET::DEPTH;

        TextureDesc Desc;
        Desc.Name        = "Invalidate state test old target";
        Desc.Type        = RESOURCE_DIM_TEX_2D;
        Desc.Width       = RTSize;
        Desc.Height      = RTSize;
        Desc.Format      = IsDepth ? TEX_FORMAT_D32_FLOAT : RTFormat;
        Desc.BindFlags   = IsDepth ? BIND_DEPTH_STENCIL : BIND_RENDER_TARGET;
        Desc.SampleCount = IsDepth ? 1 : 4;
        m_pDevice->CreateTexture(Desc, nullptr, &pOldTarget);
        ASSERT_NE(nullptr, pOldTarget);

        ITextureView* pRTV = IsDepth ? nullptr : pOldTarget->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
        ITextureView* pDSV = IsDepth ? pOldTarget->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL) : nullptr;
        m_pContext->SetRenderTargets(IsDepth ? 0 : 1, &pRTV, pDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }

    if (InvalidateState)
        m_pContext->InvalidateState();
    else
        m_pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    DrawWithoutTargets(pOutput);
    if (HasFatalFailure())
        return;

    CheckFullShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pOutput));
}

// Targets that are no longer bound in the engine must not stay bound in the command list
TEST_F(InvalidateStateTestD3D12, UnbindRenderTarget)
{
    TestNoTargets(OLD_TARGET::OUTPUT, false);
}

TEST_F(InvalidateStateTestD3D12, UnbindMultisampledRenderTarget)
{
    TestNoTargets(OLD_TARGET::MULTISAMPLED, false);
}

TEST_F(InvalidateStateTestD3D12, UnbindDepthBuffer)
{
    TestNoTargets(OLD_TARGET::DEPTH, false);
}

TEST_F(InvalidateStateTestD3D12, InvalidateRenderTarget)
{
    TestNoTargets(OLD_TARGET::OUTPUT, true);
}

TEST_F(InvalidateStateTestD3D12, InvalidateMultisampledRenderTarget)
{
    TestNoTargets(OLD_TARGET::MULTISAMPLED, true);
}

TEST_F(InvalidateStateTestD3D12, InvalidateDepthBuffer)
{
    TestNoTargets(OLD_TARGET::DEPTH, true);
}

#ifdef NTDDI_WIN10_19H1

class InvalidateShadingRateTestD3D12 : public InvalidateStateTestD3D12
{
protected:
    void SetUp() override
    {
        InvalidateStateTestD3D12::SetUp();
        if (IsSkipped())
            return;

        if (!m_pDevice->GetDeviceInfo().Features.VariableRateShading)
            GTEST_SKIP() << "Variable shading rate is not supported by this device";
    }

    bool IsTextureBasedShadingRateSupported() const
    {
        const ShadingRateProperties& SRProps = m_pDevice->GetAdapterInfo().ShadingRate;
        return (SRProps.CapFlags & SHADING_RATE_CAP_FLAG_TEXTURE_BASED) != 0 && (SRProps.Combiners & SHADING_RATE_COMBINER_OVERRIDE) != 0;
    }

    // Creates a shading rate map that selects 2x2 shading rate for the entire render target
    RefCntAutoPtr<ITexture> CreateShadingRateMap()
    {
        const ShadingRateProperties& SRProps = m_pDevice->GetAdapterInfo().ShadingRate;

        TextureDesc Desc;
        Desc.Name      = "Invalidate state test shading rate map";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = (RTSize + SRProps.MaxTileSize[0] - 1) / SRProps.MaxTileSize[0];
        Desc.Height    = (RTSize + SRProps.MaxTileSize[1] - 1) / SRProps.MaxTileSize[1];
        Desc.Format    = TEX_FORMAT_R8_UINT;
        Desc.BindFlags = BIND_SHADING_RATE;
        Desc.Usage     = USAGE_IMMUTABLE;

        const std::vector<Uint8> Rates(size_t{Desc.Width} * size_t{Desc.Height}, static_cast<Uint8>(SHADING_RATE_2X2));
        TextureSubResData        SubresData{Rates.data(), Desc.Width};
        TextureData              InitData{&SubresData, 1};

        RefCntAutoPtr<ITexture> pShadingRateMap;
        m_pDevice->CreateTexture(Desc, &InitData, &pShadingRateMap);
        return pShadingRateMap;
    }

    // Makes the shading rate map, if there is any, override the base rate
    void UseShadingRateMap()
    {
        m_pContext->SetShadingRate(SHADING_RATE_1X1, SHADING_RATE_COMBINER_PASSTHROUGH, SHADING_RATE_COMBINER_OVERRIDE);
    }

    void DrawWithShadingRateMap(ITexture* pRenderTarget)
    {
        RefCntAutoPtr<ITexture> pShadingRateMap = CreateShadingRateMap();
        ASSERT_NE(nullptr, pShadingRateMap);
        RefCntAutoPtr<IPipelineState> pPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - shading rate map", PixelParityPS, PIPELINE_SHADING_RATE_FLAG_TEXTURE_BASED);
        ASSERT_NE(nullptr, pPSO);

        SetRenderTarget(m_pContext, pRenderTarget, pShadingRateMap->GetDefaultView(TEXTURE_VIEW_SHADING_RATE));
        UseShadingRateMap();
        Draw(m_pContext, pPSO);
    }

    void TestRenderPass(bool InvalidateState);
    void TestNoTargetsAfterShadingRateMap(bool InvalidateState);
};

TEST_F(InvalidateShadingRateTestD3D12, ShadingRate)
{
    RefCntAutoPtr<IPipelineState> pPSO    = CreateGraphicsPSO(m_pDevice, "Invalidate state test - full rate", PixelParityPS);
    RefCntAutoPtr<IPipelineState> pVRSPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - variable rate", PixelParityPS, PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE);
    ASSERT_NE(nullptr, pPSO);
    ASSERT_NE(nullptr, pVRSPSO);
    RefCntAutoPtr<ITexture> pCoarseTarget = CreateRenderTarget(m_pDevice);
    RefCntAutoPtr<ITexture> pRenderTarget = CreateRenderTarget(m_pDevice);
    ASSERT_NE(nullptr, pCoarseTarget);
    ASSERT_NE(nullptr, pRenderTarget);

    SetRenderTarget(m_pContext, pCoarseTarget);
    m_pContext->SetShadingRate(SHADING_RATE_2X2, SHADING_RATE_COMBINER_PASSTHROUGH, SHADING_RATE_COMBINER_PASSTHROUGH);
    Draw(m_pContext, pVRSPSO);

    m_pContext->InvalidateState();

    SetRenderTarget(m_pContext, pRenderTarget);
    Draw(m_pContext, pPSO);

    CheckCoarseShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pCoarseTarget));
    CheckFullShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pRenderTarget));
}

TEST_F(InvalidateShadingRateTestD3D12, NativeShadingRate)
{
    RefCntAutoPtr<IPipelineState> pPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - full rate", PixelParityPS);
    ASSERT_NE(nullptr, pPSO);
    RefCntAutoPtr<ITexture> pRenderTarget = CreateRenderTarget(m_pDevice);
    ASSERT_NE(nullptr, pRenderTarget);

    CComPtr<ID3D12GraphicsCommandList5> pCmdList5;
    ASSERT_HRESULT_SUCCEEDED(GetNativeCommandList(m_pContext)->QueryInterface(IID_PPV_ARGS(&pCmdList5)));
    pCmdList5->RSSetShadingRate(D3D12_SHADING_RATE_2X2, nullptr);
    pCmdList5.Release();

    m_pContext->InvalidateState();

    SetRenderTarget(m_pContext, pRenderTarget);
    Draw(m_pContext, pPSO);

    CheckFullShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pRenderTarget));
}

TEST_F(InvalidateShadingRateTestD3D12, ShadingRateMap)
{
    if (!IsTextureBasedShadingRateSupported())
        GTEST_SKIP() << "Shading rate texture is not supported by this device";

    // The pipeline must use variable shading rate, or the engine disables the combiners
    RefCntAutoPtr<IPipelineState> pPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - variable rate", PixelParityPS, PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE);
    ASSERT_NE(nullptr, pPSO);
    RefCntAutoPtr<ITexture> pCoarseTarget = CreateRenderTarget(m_pDevice);
    RefCntAutoPtr<ITexture> pRenderTarget = CreateRenderTarget(m_pDevice);
    ASSERT_NE(nullptr, pCoarseTarget);
    ASSERT_NE(nullptr, pRenderTarget);

    DrawWithShadingRateMap(pCoarseTarget);
    if (HasFatalFailure())
        return;

    m_pContext->InvalidateState();

    SetRenderTarget(m_pContext, pRenderTarget);
    UseShadingRateMap();
    Draw(m_pContext, pPSO);

    CheckCoarseShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pCoarseTarget));
    CheckFullShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pRenderTarget));
}

// Unlike the previous test, the engine does not know that there is a shading rate map in the command list
TEST_F(InvalidateShadingRateTestD3D12, NativeShadingRateMap)
{
    if (!IsTextureBasedShadingRateSupported())
        GTEST_SKIP() << "Shading rate texture is not supported by this device";

    RefCntAutoPtr<IPipelineState> pPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - variable rate", PixelParityPS, PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE);
    ASSERT_NE(nullptr, pPSO);
    RefCntAutoPtr<ITexture> pRenderTarget   = CreateRenderTarget(m_pDevice);
    RefCntAutoPtr<ITexture> pShadingRateMap = CreateShadingRateMap();
    ASSERT_NE(nullptr, pRenderTarget);
    ASSERT_NE(nullptr, pShadingRateMap);

    // Start with a new command list
    m_pContext->Flush();

    StateTransitionDesc Barrier{pShadingRateMap, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADING_RATE, STATE_TRANSITION_FLAG_UPDATE_STATE};
    m_pContext->TransitionResourceStates(1, &Barrier);

    CComPtr<ID3D12GraphicsCommandList5> pCmdList5;
    ASSERT_HRESULT_SUCCEEDED(GetNativeCommandList(m_pContext)->QueryInterface(IID_PPV_ARGS(&pCmdList5)));
    pCmdList5->RSSetShadingRateImage(static_cast<ID3D12Resource*>(reinterpret_cast<void*>(pShadingRateMap->GetNativeHandle())));
    pCmdList5.Release();

    m_pContext->InvalidateState();

    SetRenderTarget(m_pContext, pRenderTarget);
    UseShadingRateMap();
    Draw(m_pContext, pPSO);

    CheckFullShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pRenderTarget));
}

void InvalidateShadingRateTestD3D12::TestRenderPass(bool InvalidateState)
{
    if (!IsTextureBasedShadingRateSupported())
        GTEST_SKIP() << "Shading rate texture is not supported by this device";

    RefCntAutoPtr<ITexture> pCoarseTarget = CreateRenderTarget(m_pDevice);
    RefCntAutoPtr<ITexture> pRenderTarget = CreateRenderTarget(m_pDevice);
    ASSERT_NE(nullptr, pCoarseTarget);
    ASSERT_NE(nullptr, pRenderTarget);

    RenderPassAttachmentDesc Attachment;
    Attachment.Format       = RTFormat;
    Attachment.InitialState = RESOURCE_STATE_RENDER_TARGET;
    Attachment.FinalState   = RESOURCE_STATE_RENDER_TARGET;
    Attachment.LoadOp       = ATTACHMENT_LOAD_OP_CLEAR;
    Attachment.StoreOp      = ATTACHMENT_STORE_OP_STORE;

    AttachmentReference RTAttachmentRef{0, RESOURCE_STATE_RENDER_TARGET};
    SubpassDesc         Subpass;
    Subpass.RenderTargetAttachmentCount = 1;
    Subpass.pRenderTargetAttachments    = &RTAttachmentRef;

    RenderPassDesc RPDesc;
    RPDesc.Name            = "Invalidate state test render pass";
    RPDesc.AttachmentCount = 1;
    RPDesc.pAttachments    = &Attachment;
    RPDesc.SubpassCount    = 1;
    RPDesc.pSubpasses      = &Subpass;
    RefCntAutoPtr<IRenderPass> pRenderPass;
    m_pDevice->CreateRenderPass(RPDesc, &pRenderPass);
    ASSERT_NE(nullptr, pRenderPass);

    ITextureView*   pAttachments[] = {pRenderTarget->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};
    FramebufferDesc FBDesc;
    FBDesc.Name            = "Invalidate state test framebuffer";
    FBDesc.pRenderPass     = pRenderPass;
    FBDesc.AttachmentCount = 1;
    FBDesc.ppAttachments   = pAttachments;
    RefCntAutoPtr<IFramebuffer> pFramebuffer;
    m_pDevice->CreateFramebuffer(FBDesc, &pFramebuffer);
    ASSERT_NE(nullptr, pFramebuffer);

    RefCntAutoPtr<IPipelineState> pPSO = CreateGraphicsPSO(m_pDevice, "Invalidate state test - render pass", PixelParityPS, PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE, pRenderPass);
    ASSERT_NE(nullptr, pPSO);

    DrawWithShadingRateMap(pCoarseTarget);
    if (HasFatalFailure())
        return;

    if (InvalidateState)
        m_pContext->InvalidateState();

    OptimizedClearValue    ClearValue;
    BeginRenderPassAttribs RPBeginInfo;
    RPBeginInfo.pRenderPass         = pRenderPass;
    RPBeginInfo.pFramebuffer        = pFramebuffer;
    RPBeginInfo.ClearValueCount     = 1;
    RPBeginInfo.pClearValues        = &ClearValue;
    RPBeginInfo.StateTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    m_pContext->BeginRenderPass(RPBeginInfo);
    UseShadingRateMap();
    Draw(m_pContext, pPSO);
    m_pContext->EndRenderPass();

    CheckCoarseShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pCoarseTarget));
    CheckFullShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pRenderTarget));
}

// A shading rate map bound with SetRenderTargetsExt() must not be used by a render pass that has none
TEST_F(InvalidateShadingRateTestD3D12, RenderPassAfterShadingRateMap)
{
    TestRenderPass(false);
}

TEST_F(InvalidateShadingRateTestD3D12, RenderPassAfterInvalidateState)
{
    TestRenderPass(true);
}

void InvalidateShadingRateTestD3D12::TestNoTargetsAfterShadingRateMap(bool InvalidateState)
{
    if (!IsTextureBasedShadingRateSupported())
        GTEST_SKIP() << "Shading rate texture is not supported by this device";

    RefCntAutoPtr<ITexture> pCoarseTarget = CreateRenderTarget(m_pDevice);
    RefCntAutoPtr<ITexture> pOutput       = CreateRenderTarget(m_pDevice, BIND_UNORDERED_ACCESS);
    ASSERT_NE(nullptr, pCoarseTarget);
    ASSERT_NE(nullptr, pOutput);

    // Clear the output
    SetRenderTarget(m_pContext, pOutput);

    DrawWithShadingRateMap(pCoarseTarget);
    if (HasFatalFailure())
        return;

    if (InvalidateState)
        m_pContext->InvalidateState();
    else
        m_pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    UseShadingRateMap();
    DrawWithoutTargets(pOutput, PIPELINE_SHADING_RATE_FLAG_PER_PRIMITIVE);
    if (HasFatalFailure())
        return;

    CheckCoarseShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pCoarseTarget));
    CheckFullShadingRate(ReadRenderTarget(m_pDevice, m_pContext, pOutput));
}

// A shading rate map must be unbound together with the render targets
TEST_F(InvalidateShadingRateTestD3D12, NoTargetsAfterShadingRateMap)
{
    TestNoTargetsAfterShadingRateMap(false);
}

TEST_F(InvalidateShadingRateTestD3D12, NoTargetsAfterInvalidateState)
{
    TestNoTargetsAfterShadingRateMap(true);
}

#endif // NTDDI_WIN10_19H1

} // namespace
