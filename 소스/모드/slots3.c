/* 가상표 칸 번호를 윈도우 헤더에서 직접 계산 (손으로 적은 번호 실수 방지) — 3단계용 */
#include <windows.h>
#include <stddef.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#define SLOT(T, M) ((int)(offsetof(T##Vtbl, M) / sizeof(void *)))

/* IDXGISwapChain4 (대리 화면판이 채울 칸) */
const int SC_QueryInterface = SLOT(IDXGISwapChain4, QueryInterface);
const int SC_AddRef = SLOT(IDXGISwapChain4, AddRef);
const int SC_Release = SLOT(IDXGISwapChain4, Release);
const int SC_SetPrivateData = SLOT(IDXGISwapChain4, SetPrivateData);
const int SC_SetPrivateDataInterface = SLOT(IDXGISwapChain4, SetPrivateDataInterface);
const int SC_GetPrivateData = SLOT(IDXGISwapChain4, GetPrivateData);
const int SC_GetParent = SLOT(IDXGISwapChain4, GetParent);
const int SC_GetDevice = SLOT(IDXGISwapChain4, GetDevice);
const int SC_Present = SLOT(IDXGISwapChain4, Present);
const int SC_GetBuffer = SLOT(IDXGISwapChain4, GetBuffer);
const int SC_SetFullscreenState = SLOT(IDXGISwapChain4, SetFullscreenState);
const int SC_GetFullscreenState = SLOT(IDXGISwapChain4, GetFullscreenState);
const int SC_GetDesc = SLOT(IDXGISwapChain4, GetDesc);
const int SC_ResizeBuffers = SLOT(IDXGISwapChain4, ResizeBuffers);
const int SC_ResizeTarget = SLOT(IDXGISwapChain4, ResizeTarget);
const int SC_GetContainingOutput = SLOT(IDXGISwapChain4, GetContainingOutput);
const int SC_GetFrameStatistics = SLOT(IDXGISwapChain4, GetFrameStatistics);
const int SC_GetLastPresentCount = SLOT(IDXGISwapChain4, GetLastPresentCount);
const int SC_GetDesc1 = SLOT(IDXGISwapChain4, GetDesc1);
const int SC_GetFullscreenDesc = SLOT(IDXGISwapChain4, GetFullscreenDesc);
const int SC_GetHwnd = SLOT(IDXGISwapChain4, GetHwnd);
const int SC_GetCoreWindow = SLOT(IDXGISwapChain4, GetCoreWindow);
const int SC_Present1 = SLOT(IDXGISwapChain4, Present1);
const int SC_IsTemporaryMonoSupported = SLOT(IDXGISwapChain4, IsTemporaryMonoSupported);
const int SC_GetRestrictToOutput = SLOT(IDXGISwapChain4, GetRestrictToOutput);
const int SC_SetBackgroundColor = SLOT(IDXGISwapChain4, SetBackgroundColor);
const int SC_GetBackgroundColor = SLOT(IDXGISwapChain4, GetBackgroundColor);
const int SC_SetRotation = SLOT(IDXGISwapChain4, SetRotation);
const int SC_GetRotation = SLOT(IDXGISwapChain4, GetRotation);
const int SC_SetSourceSize = SLOT(IDXGISwapChain4, SetSourceSize);
const int SC_GetSourceSize = SLOT(IDXGISwapChain4, GetSourceSize);
const int SC_SetMaximumFrameLatency = SLOT(IDXGISwapChain4, SetMaximumFrameLatency);
const int SC_GetMaximumFrameLatency = SLOT(IDXGISwapChain4, GetMaximumFrameLatency);
const int SC_GetFrameLatencyWaitableObject = SLOT(IDXGISwapChain4, GetFrameLatencyWaitableObject);
const int SC_SetMatrixTransform = SLOT(IDXGISwapChain4, SetMatrixTransform);
const int SC_GetMatrixTransform = SLOT(IDXGISwapChain4, GetMatrixTransform);
const int SC_GetCurrentBackBufferIndex = SLOT(IDXGISwapChain4, GetCurrentBackBufferIndex);
const int SC_CheckColorSpaceSupport = SLOT(IDXGISwapChain4, CheckColorSpaceSupport);
const int SC_SetColorSpace1 = SLOT(IDXGISwapChain4, SetColorSpace1);
const int SC_ResizeBuffers1 = SLOT(IDXGISwapChain4, ResizeBuffers1);
const int SC_SetHDRMetaData = SLOT(IDXGISwapChain4, SetHDRMetaData);
const int SC_Count = (int)(sizeof(IDXGISwapChain4Vtbl) / sizeof(void *));

/* 팩토리 */
const int F_CreateSwapChain = SLOT(IDXGIFactory, CreateSwapChain);
const int F_CreateSwapChainForHwnd = SLOT(IDXGIFactory2, CreateSwapChainForHwnd);
const int F_MakeWindowAssociation = SLOT(IDXGIFactory, MakeWindowAssociation);

/* D3D11 장치 */
const int D_CreateTexture2D = SLOT(ID3D11Device, CreateTexture2D);
/* 9단계 R2: 톤맵 셰이더 뽑기 (시험 때만) */
const int D_CreatePixelShader = SLOT(ID3D11Device, CreatePixelShader);
const int D_CreateVertexShader = SLOT(ID3D11Device, CreateVertexShader);
/* 11단계 R1: 끊김 원인 재기 (시험 때만) */
const int D_CreateBuffer = SLOT(ID3D11Device, CreateBuffer);
const int D_CreateGeometryShader = SLOT(ID3D11Device, CreateGeometryShader);
const int D_CreateComputeShader = SLOT(ID3D11Device, CreateComputeShader);
const int D_CreateInputLayout = SLOT(ID3D11Device, CreateInputLayout);

/* D3D11 문맥 (4단계 감시 자리 — d3d11 이 바꿔 쓰지 않는 칸만) */
const int C_VSSetConstantBuffers = SLOT(ID3D11DeviceContext, VSSetConstantBuffers);
const int C_PSSetShaderResources = SLOT(ID3D11DeviceContext, PSSetShaderResources);
const int C_Map = SLOT(ID3D11DeviceContext, Map);
const int C_Unmap = SLOT(ID3D11DeviceContext, Unmap);
const int C_OMSetRenderTargets = SLOT(ID3D11DeviceContext, OMSetRenderTargets);
const int C_OMSetRenderTargetsAndUAV = SLOT(ID3D11DeviceContext, OMSetRenderTargetsAndUnorderedAccessViews);
const int C_RSSetViewports = SLOT(ID3D11DeviceContext, RSSetViewports);
const int C_RSSetScissorRects = SLOT(ID3D11DeviceContext, RSSetScissorRects);
const int C_RSGetViewports = SLOT(ID3D11DeviceContext, RSGetViewports);
const int C_RSGetScissorRects = SLOT(ID3D11DeviceContext, RSGetScissorRects);
const int C_Draw = SLOT(ID3D11DeviceContext, Draw);
const int C_ClearRenderTargetView = SLOT(ID3D11DeviceContext, ClearRenderTargetView);
const int C_ClearDepthStencilView = SLOT(ID3D11DeviceContext, ClearDepthStencilView);
const int C_PSSetSamplers = SLOT(ID3D11DeviceContext, PSSetSamplers);
const int C_PSGetSamplers = SLOT(ID3D11DeviceContext, PSGetSamplers);
const int C_PSSetShader = SLOT(ID3D11DeviceContext, PSSetShader);
const int C_UpdateSubresource = SLOT(ID3D11DeviceContext, UpdateSubresource);

/* 14단계 성능 측정: 그리기 호출 세기 */
const int C_DrawIndexed = SLOT(ID3D11DeviceContext, DrawIndexed);
const int C_DrawIndexedInstanced = SLOT(ID3D11DeviceContext, DrawIndexedInstanced);
const int C_DrawInstanced = SLOT(ID3D11DeviceContext, DrawInstanced);
const int C_Dispatch = SLOT(ID3D11DeviceContext, Dispatch);
const int C_ExecuteCommandList = SLOT(ID3D11DeviceContext, ExecuteCommandList);

/* S14-R34: D3D12 장치 — 그래픽 자원 만들기 (성능 시험 때만 걸어 누가 만들고 안 지우나 셈) */
const int D12_CreateCommittedResource = SLOT(ID3D12Device, CreateCommittedResource);
const int D12_CreateHeap = SLOT(ID3D12Device, CreateHeap);
const int D12_CreatePlacedResource = SLOT(ID3D12Device, CreatePlacedResource);
const int D12_CreateCommittedResource1 = SLOT(ID3D12Device4, CreateCommittedResource1);
const int D12_CreateHeap1 = SLOT(ID3D12Device4, CreateHeap1);
const int D12_CreateCommittedResource2 = SLOT(ID3D12Device8, CreateCommittedResource2);
const int D12_CreatePlacedResource1 = SLOT(ID3D12Device8, CreatePlacedResource1);
const int D12_CreateCommittedResource3 = SLOT(ID3D12Device10, CreateCommittedResource3);
const int D12_CreatePlacedResource2 = SLOT(ID3D12Device10, CreatePlacedResource2);
