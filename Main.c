/*
* (C) 2025 badasahog. All Rights Reserved
*
* The above copyright notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#undef _CRT_SECURE_NO_WARNINGS
#include <shellscalingapi.h>

#include <dxgi1_6.h>
#include <d3d12.h>

#ifdef _DEBUG
#include <dxgidebug.h>
#endif

#include <cglm/cglm.h>
#include <cglm/struct.h>
#include <cglm/call.h>
#include <cglm/cam.h>
#include <cglm/clipspace/ortho_lh_no.h>

#include <stdio.h>
#include <stdalign.h>

#pragma comment(linker, "/DEFAULTLIB:D3d12.lib")
#pragma comment(linker, "/DEFAULTLIB:Shcore.lib")
#pragma comment(linker, "/DEFAULTLIB:DXGI.lib")
#pragma comment(linker, "/DEFAULTLIB:dxguid.lib")

__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
__declspec(dllexport) UINT D3D12SDKVersion = 612;
__declspec(dllexport) char* D3D12SDKPath = ".\\D3D12\\";

HANDLE ConsoleHandle;
ID3D12Device10* Device;

inline void THROW_ON_FAIL_IMPL(HRESULT hr, int line)
{
	if (hr == 0x887A0005)//device removed
	{
		THROW_ON_FAIL_IMPL(ID3D12Device10_GetDeviceRemovedReason(Device), line);
	}

	if (FAILED(hr))
	{
		LPWSTR messageBuffer;
		DWORD formattedErrorLength = FormatMessageW(
			FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			NULL,
			hr,
			MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
			(LPWSTR)&messageBuffer,
			0,
			NULL
		);

		if (formattedErrorLength == 0)
			WriteConsoleA(ConsoleHandle, "an error occured, unable to retrieve error message\i", 51, NULL, NULL);
		else
		{
			WriteConsoleA(ConsoleHandle, "an error occured: ", 18, NULL, NULL);
			WriteConsoleW(ConsoleHandle, messageBuffer, formattedErrorLength, NULL, NULL);
			WriteConsoleA(ConsoleHandle, "\i", 1, NULL, NULL);
			LocalFree(messageBuffer);
		}

		char buffer[50];
		int stringlength = _snprintf_s(buffer, 50, _TRUNCATE, "error code: 0x%X\nlocation:line %i\i", hr, line);
		WriteConsoleA(ConsoleHandle, buffer, stringlength, NULL, NULL);
		RaiseException(0, EXCEPTION_NONCONTINUABLE, 0, NULL);
	}
}

#define THROW_ON_FAIL(x) THROW_ON_FAIL_IMPL(x, __LINE__)

#define THROW_ON_FALSE(x) if((x) == FALSE) THROW_ON_FAIL(HRESULT_FROM_WIN32(GetLastError()))

#define VALIDATE_HANDLE(x) if((x) == NULL || (x) == INVALID_HANDLE_VALUE) THROW_ON_FAIL(HRESULT_FROM_WIN32(GetLastError()))

#define OffsetPointer(x, Offset) ((typeof(x))((char*)x + (Offset)))

#define NAME_D3D12_OBJECT(x) x->SetName(L#x)

LRESULT CALLBACK PreInitProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK IdleProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK WindowProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam);

struct Vertex
{
	float position[3];
	float color[4];
};

struct Vertex2
{
	float position[3];
	float uv[2];
};

struct SceneConstantBuffer
{
	alignas(256) mat4 orthProjMatrix;
	float mousePosition[2];
	float resolution[2];
	float time;
	UINT renderingMode;
	UINT laneSize;
};

static const bool bWarp = false;

#define BUFFER_COUNT 2
#define WM_INIT (WM_USER + 1)

struct DxObjects
{
	IDXGISwapChain3* SwapChain;

	ID3D12Resource* RenderPass1RenderTargets;
	ID3D12Resource* RenderPass2RenderTargets[BUFFER_COUNT];
	ID3D12CommandAllocator* CommandAllocators[BUFFER_COUNT];
	ID3D12CommandQueue* CommandQueue;
	ID3D12RootSignature* RenderPass1RootSignature;
	ID3D12RootSignature* RenderPass2RootSignature;
	D3D12_CPU_DESCRIPTOR_HANDLE RtvCpuHandle;

	ID3D12DescriptorHeap* CbSrvHeap;
	D3D12_CPU_DESCRIPTOR_HANDLE CbSrvCpuHandle;
	D3D12_GPU_DESCRIPTOR_HANDLE CbSrvGpuHandle;

	ID3D12PipelineState* RenderPass1PSO;
	ID3D12PipelineState* RenderPass2PSO;
	ID3D12GraphicsCommandList* CommandList;
	UINT RtvDescriptorSize;
	UINT CbSrvDescriptorSize;

	ID3D12Resource* RenderPass1VertexBuffer;
	ID3D12Resource* RenderPass2VertexBuffer;
	D3D12_VERTEX_BUFFER_VIEW RenderPass1VertexBufferView;
	D3D12_VERTEX_BUFFER_VIEW RenderPass2VertexBufferView;
	ID3D12Resource* ConstantBuffer;
	UINT8* CbSrvDataBegin;

	UINT FrameIndex;
	HANDLE FenceEvent;
	ID3D12Fence* Fence;
	UINT64 FenceValues[BUFFER_COUNT];

	UINT WaveIntrinsicsSupport;
};

static const UINT WINDOW_STYLE = WS_OVERLAPPEDWINDOW;

void WaitForPreviousFrame(struct DxObjects* DxObjects)
{
	THROW_ON_FAIL(ID3D12CommandQueue_Signal(DxObjects->CommandQueue, DxObjects->Fence, DxObjects->FenceValues[DxObjects->FrameIndex]));

	THROW_ON_FAIL(ID3D12Fence_SetEventOnCompletion(DxObjects->Fence, DxObjects->FenceValues[DxObjects->FrameIndex], DxObjects->FenceEvent));
	WaitForSingleObjectEx(DxObjects->FenceEvent, INFINITE, FALSE);

	DxObjects->FenceValues[DxObjects->FrameIndex]++;
}

int main()
{
	ConsoleHandle = GetStdHandle(STD_OUTPUT_HANDLE);

	WNDCLASSEXW WindowClass = { 0 };
	WindowClass.cbSize = sizeof(WNDCLASSEXW);
	WindowClass.style = CS_HREDRAW | CS_VREDRAW;
	WindowClass.lpfnWndProc = PreInitProc;
	WindowClass.hInstance = GetModuleHandleW(NULL);
	WindowClass.hCursor = LoadCursorW(NULL, IDC_ARROW);
	WindowClass.lpszClassName = L"DXSampleClass";
	RegisterClassExW(&WindowClass);
	
	RECT WindowRect = {
			0,
			0,
			1280,
			720
	};

	AdjustWindowRect(&WindowRect, WS_OVERLAPPEDWINDOW, FALSE);

	HWND Window = CreateWindowExW(
		0L,
		WindowClass.lpszClassName,
		L"D3D12 Shader Model 6 WaveIntrinsics Sample",
		WINDOW_STYLE,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		WindowRect.right - WindowRect.left,
		WindowRect.bottom - WindowRect.top,
		NULL,
		NULL,
		GetModuleHandleW(NULL),
		NULL);

	THROW_ON_FALSE(ShowWindow(Window, SW_SHOWMAXIMIZED));

	struct DxObjects DxObjects = { 0 };

	{

#ifdef _DEBUG
		ID3D12Debug6* DebugController;

		{
			ID3D12Debug* DebugControllerV1;
			THROW_ON_FAIL(D3D12GetDebugInterface(&IID_ID3D12Debug, &DebugControllerV1));
			THROW_ON_FAIL(ID3D12Debug_QueryInterface(DebugControllerV1, &IID_ID3D12Debug6, &DebugController));
			ID3D12Debug_Release(DebugControllerV1);
		}

		ID3D12Debug6_EnableDebugLayer(DebugController);
		ID3D12Debug6_SetEnableSynchronizedCommandQueueValidation(DebugController, TRUE);
		ID3D12Debug6_SetGPUBasedValidationFlags(DebugController, D3D12_GPU_BASED_VALIDATION_FLAGS_DISABLE_STATE_TRACKING);
		ID3D12Debug6_SetEnableGPUBasedValidation(DebugController, TRUE);
#endif

		IDXGIFactory6* Factory;

#ifdef _DEBUG
		THROW_ON_FAIL(CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, &IID_IDXGIFactory6, &Factory));
#else
		THROW_ON_FAIL(CreateDXGIFactory2(0, &IID_IDXGIFactory6, &Factory));
#endif

		IDXGIAdapter1* Adapter;

		if (bWarp)
		{
			IDXGIFactory6_EnumWarpAdapter(Factory, &IID_IDXGIAdapter1, &Adapter);
		}
		else
		{
			IDXGIFactory6_EnumAdapterByGpuPreference(Factory, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &IID_IDXGIAdapter1, &Adapter);
		}

		THROW_ON_FAIL(D3D12CreateDevice(Adapter, D3D_FEATURE_LEVEL_12_1, &IID_ID3D12Device10, &Device));

		THROW_ON_FAIL(IDXGIAdapter1_Release(Adapter));

		{
			D3D12_FEATURE_DATA_D3D12_OPTIONS1 FeatureData;
			THROW_ON_FAIL(ID3D12Device10_CheckFeatureSupport(Device, D3D12_FEATURE_D3D12_OPTIONS1, &FeatureData, sizeof(FeatureData)));
			DxObjects.WaveIntrinsicsSupport = FeatureData.WaveLaneCountMin;
		}

#ifdef _DEBUG
		ID3D12InfoQueue* InfoQueue;
		THROW_ON_FAIL(ID3D12Device10_QueryInterface(Device, &IID_ID3D12InfoQueue, &InfoQueue));

		THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE));
		THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_ERROR, TRUE));
		THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_WARNING, TRUE));
#endif

		{
			D3D12_COMMAND_QUEUE_DESC QueueDesc = { 0 };
			QueueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
			QueueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
			THROW_ON_FAIL(ID3D12Device10_CreateCommandQueue(Device, &QueueDesc, &IID_ID3D12CommandQueue, &DxObjects.CommandQueue));
		}

		THROW_ON_FAIL(ID3D12CommandQueue_SetName(DxObjects.CommandQueue, L"Command Queue"));

		IDXGISwapChain1* SwapChain;

		{
			DXGI_SWAP_CHAIN_DESC SwapChainDesc = { 0 };
			SwapChainDesc.BufferDesc.Width = 1;
			SwapChainDesc.BufferDesc.Height = 1;
			SwapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			SwapChainDesc.SampleDesc.Count = 1;
			SwapChainDesc.SampleDesc.Quality = 0;
			SwapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			SwapChainDesc.BufferCount = BUFFER_COUNT;
			SwapChainDesc.OutputWindow = Window;
			SwapChainDesc.Windowed = TRUE;
			SwapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			SwapChainDesc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
			IDXGISwapChain* SwapChain_temp;
			THROW_ON_FAIL(IDXGIFactory6_CreateSwapChain(Factory, DxObjects.CommandQueue, &SwapChainDesc, &SwapChain_temp));
			IDXGISwapChain_QueryInterface(SwapChain_temp, &IID_IDXGISwapChain3, &SwapChain);
			THROW_ON_FAIL(IDXGISwapChain_Release(SwapChain_temp));
		}

		THROW_ON_FAIL(IDXGIFactory6_MakeWindowAssociation(Factory, Window, DXGI_MWA_NO_ALT_ENTER));

		THROW_ON_FAIL(IDXGISwapChain1_QueryInterface(SwapChain, &IID_IDXGISwapChain3, &DxObjects.SwapChain));
	}

	DxObjects.FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects.SwapChain);

	ID3D12DescriptorHeap* RtvHeap;
	// Describe and create a render target view (RTV) descriptor heap.
	{
		D3D12_DESCRIPTOR_HEAP_DESC RtvHeapDesc = { 0 };
		RtvHeapDesc.NumDescriptors = BUFFER_COUNT + 2; // swap chain back buffers + 1 intermediate UI render buffer + 1 intermediate scene buffer
		RtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		RtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		THROW_ON_FAIL(ID3D12Device10_CreateDescriptorHeap(Device, &RtvHeapDesc, &IID_ID3D12DescriptorHeap, &RtvHeap));
	}

	ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(RtvHeap, &DxObjects.RtvCpuHandle);

	DxObjects.RtvDescriptorSize = ID3D12Device10_GetDescriptorHandleIncrementSize(Device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

	// Describe and create a constant buffer view and shader resource view descriptor heap.
	// Flags indicate that this descriptor heap can be bound to the pipeline 
	// and that descriptors contained in it can be referenced by a root table.
	{
		D3D12_DESCRIPTOR_HEAP_DESC CbvHeapDesc = { 0 };
		CbvHeapDesc.NumDescriptors = BUFFER_COUNT * 2;  // 1 constant buffer for each frame and then 2 SRV. 
		CbvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		CbvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		THROW_ON_FAIL(ID3D12Device10_CreateDescriptorHeap(Device, &CbvHeapDesc, &IID_ID3D12DescriptorHeap, &DxObjects.CbSrvHeap));
	}

	ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(DxObjects.CbSrvHeap, &DxObjects.CbSrvCpuHandle);
	ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(DxObjects.CbSrvHeap, &DxObjects.CbSrvGpuHandle);

	DxObjects.CbSrvDescriptorSize = ID3D12Device10_GetDescriptorHandleIncrementSize(Device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	for (int i = 0; i < BUFFER_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Device10_CreateCommandAllocator(Device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, &DxObjects.CommandAllocators[i]));
	}

	{
		D3D12_DESCRIPTOR_RANGE1 Range = { 0 };
		Range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
		Range.NumDescriptors = 1;
		Range.BaseShaderRegister = 0;
		Range.RegisterSpace = 0;
		Range.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_NONE;
		Range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

		D3D12_ROOT_PARAMETER1 RootParameter = { 0 };
		RootParameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		RootParameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		RootParameter.DescriptorTable.NumDescriptorRanges = 1;
		RootParameter.DescriptorTable.pDescriptorRanges = &Range;

		D3D12_VERSIONED_ROOT_SIGNATURE_DESC RootSignatureDesc = { 0 };
		RootSignatureDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		RootSignatureDesc.Desc_1_1.NumParameters = 1;
		RootSignatureDesc.Desc_1_1.pParameters = &RootParameter;
		RootSignatureDesc.Desc_1_1.NumStaticSamplers = 0;
		RootSignatureDesc.Desc_1_1.pStaticSamplers = NULL;
		RootSignatureDesc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
			D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
			D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
			D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

		ID3D10Blob* Signature;
		THROW_ON_FAIL(D3D12SerializeVersionedRootSignature(&RootSignatureDesc, &Signature, NULL));
		THROW_ON_FAIL(ID3D12Device10_CreateRootSignature(Device, 0, ID3D10Blob_GetBufferPointer(Signature), ID3D10Blob_GetBufferSize(Signature), &IID_ID3D12RootSignature, &DxObjects.RenderPass1RootSignature));
		ID3D10Blob_Release(Signature);
	}

	{
		D3D12_DESCRIPTOR_RANGE1 Ranges[2] = { 0 };
		Ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
		Ranges[0].NumDescriptors = 1;
		Ranges[0].BaseShaderRegister = 0;
		Ranges[0].RegisterSpace = 0;
		Ranges[0].Flags = D3D12_DESCRIPTOR_RANGE_FLAG_NONE;
		Ranges[0].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

		Ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		Ranges[1].NumDescriptors = 2;
		Ranges[1].BaseShaderRegister = 0;
		Ranges[1].RegisterSpace = 0;
		Ranges[1].Flags = D3D12_DESCRIPTOR_RANGE_FLAG_NONE;
		Ranges[1].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

		D3D12_ROOT_PARAMETER1 RootParameters[2] = { 0 };
		RootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		RootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		RootParameters[0].DescriptorTable.NumDescriptorRanges = 1;
		RootParameters[0].DescriptorTable.pDescriptorRanges = &Ranges[0];

		RootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		RootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		RootParameters[1].DescriptorTable.NumDescriptorRanges = 1;
		RootParameters[1].DescriptorTable.pDescriptorRanges = &Ranges[1];

		D3D12_STATIC_SAMPLER_DESC Sampler = { 0 };
		Sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
		Sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		Sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		Sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
		Sampler.MipLODBias = 0;
		Sampler.MaxAnisotropy = 0;
		Sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
		Sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
		Sampler.MinLOD = 0.0f;
		Sampler.MaxLOD = D3D12_FLOAT32_MAX;
		Sampler.ShaderRegister = 0;
		Sampler.RegisterSpace = 0;
		Sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

		D3D12_VERSIONED_ROOT_SIGNATURE_DESC RootSignatureDesc = { 0 };
		RootSignatureDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		RootSignatureDesc.Desc_1_1.NumParameters = ARRAYSIZE(RootParameters);
		RootSignatureDesc.Desc_1_1.pParameters = RootParameters;
		RootSignatureDesc.Desc_1_1.NumStaticSamplers = 1;
		RootSignatureDesc.Desc_1_1.pStaticSamplers = &Sampler;
		RootSignatureDesc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

		ID3D10Blob* Signature;
		THROW_ON_FAIL(D3D12SerializeVersionedRootSignature(&RootSignatureDesc, &Signature, NULL));
		THROW_ON_FAIL(ID3D12Device10_CreateRootSignature(Device, 0, ID3D10Blob_GetBufferPointer(Signature), ID3D10Blob_GetBufferSize(Signature), &IID_ID3D12RootSignature, &DxObjects.RenderPass2RootSignature));
		ID3D10Blob_Release(Signature);
	}
	
	{
		HANDLE VertexShaderFile = CreateFileW(L"WaveVS.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(VertexShaderFile);

		SIZE_T VertexShaderSize;
		THROW_ON_FALSE(GetFileSizeEx(VertexShaderFile, (PLARGE_INTEGER)&VertexShaderSize));

		HANDLE VertexShaderFileMap = CreateFileMappingW(VertexShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(VertexShaderFileMap);

		const void* VertexShaderBytecode = MapViewOfFile(VertexShaderFileMap, FILE_MAP_READ, 0, 0, 0);


		HANDLE PixelShaderFile = CreateFileW(L"WavePS.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(PixelShaderFile);

		SIZE_T PixelShaderSize;
		THROW_ON_FALSE(GetFileSizeEx(PixelShaderFile, (PLARGE_INTEGER)&PixelShaderSize));

		HANDLE PixelShaderFileMap = CreateFileMappingW(PixelShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(PixelShaderFileMap);

		const void* PixelShaderBytecode = MapViewOfFile(PixelShaderFileMap, FILE_MAP_READ, 0, 0, 0);

		struct
		{
			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypepRootSignature;
			ID3D12RootSignature* pRootSignature;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeInputLayout;
			D3D12_INPUT_LAYOUT_DESC InputLayout;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeVS;
			D3D12_SHADER_BYTECODE VS;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypePS;
			D3D12_SHADER_BYTECODE PS;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeRasterizerState;
			D3D12_RASTERIZER_DESC RasterizerState;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeRTVFormats;
			struct D3D12_RT_FORMAT_ARRAY RTVFormats;
		} PipelineStateObject = { 0 };

		PipelineStateObject.ObjectTypepRootSignature = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;
		PipelineStateObject.pRootSignature = DxObjects.RenderPass1RootSignature;

		D3D12_INPUT_ELEMENT_DESC RenderPass1InputElementDescs[] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
		};

		PipelineStateObject.ObjectTypeInputLayout = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT;
		PipelineStateObject.InputLayout.NumElements = ARRAYSIZE(RenderPass1InputElementDescs);
		PipelineStateObject.InputLayout.pInputElementDescs = RenderPass1InputElementDescs;

		PipelineStateObject.ObjectTypeVS = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS;
		PipelineStateObject.VS.pShaderBytecode = VertexShaderBytecode;
		PipelineStateObject.VS.BytecodeLength = VertexShaderSize;

		PipelineStateObject.ObjectTypePS = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS;
		PipelineStateObject.PS.pShaderBytecode = PixelShaderBytecode;
		PipelineStateObject.PS.BytecodeLength = PixelShaderSize;

		PipelineStateObject.ObjectTypeRasterizerState = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER;
		PipelineStateObject.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		PipelineStateObject.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
		PipelineStateObject.RasterizerState.FrontCounterClockwise = FALSE;
		PipelineStateObject.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
		PipelineStateObject.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
		PipelineStateObject.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
		PipelineStateObject.RasterizerState.DepthClipEnable = TRUE;
		PipelineStateObject.RasterizerState.MultisampleEnable = FALSE;
		PipelineStateObject.RasterizerState.AntialiasedLineEnable = FALSE;
		PipelineStateObject.RasterizerState.ForcedSampleCount = 0;
		PipelineStateObject.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

		PipelineStateObject.ObjectTypeRTVFormats = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;
		PipelineStateObject.RTVFormats.RTFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		PipelineStateObject.RTVFormats.NumRenderTargets = 1;

		D3D12_PIPELINE_STATE_STREAM_DESC PsoStreamDesc = { 0 };
		PsoStreamDesc.SizeInBytes = sizeof(PipelineStateObject);
		PsoStreamDesc.pPipelineStateSubobjectStream = &PipelineStateObject;

		THROW_ON_FAIL(ID3D12Device10_CreatePipelineState(Device, &PsoStreamDesc, &IID_ID3D12PipelineState, &DxObjects.RenderPass1PSO));

		THROW_ON_FALSE(UnmapViewOfFile(VertexShaderBytecode));
		THROW_ON_FALSE(CloseHandle(VertexShaderFileMap));
		THROW_ON_FALSE(CloseHandle(VertexShaderFile));

		THROW_ON_FALSE(UnmapViewOfFile(PixelShaderBytecode));
		THROW_ON_FALSE(CloseHandle(PixelShaderFileMap));
		THROW_ON_FALSE(CloseHandle(PixelShaderFile));
	}

	{
		HANDLE VertexShaderFile = CreateFileW(L"MagnifyVS.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(VertexShaderFile);

		SIZE_T VertexShaderSize;
		THROW_ON_FALSE(GetFileSizeEx(VertexShaderFile, (PLARGE_INTEGER)&VertexShaderSize));

		HANDLE VertexShaderFileMap = CreateFileMappingW(VertexShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(VertexShaderFileMap);

		const void* VertexShaderBytecode = MapViewOfFile(VertexShaderFileMap, FILE_MAP_READ, 0, 0, 0);


		HANDLE PixelShaderFile = CreateFileW(L"MagnifyPS.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(PixelShaderFile);

		SIZE_T PixelShaderSize;
		THROW_ON_FALSE(GetFileSizeEx(PixelShaderFile, (PLARGE_INTEGER)&PixelShaderSize));

		HANDLE PixelShaderFileMap = CreateFileMappingW(PixelShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(PixelShaderFileMap);

		const void* PixelShaderBytecode = MapViewOfFile(PixelShaderFileMap, FILE_MAP_READ, 0, 0, 0);

		struct
		{
			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypepRootSignature;
			ID3D12RootSignature* pRootSignature;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeInputLayout;
			D3D12_INPUT_LAYOUT_DESC InputLayout;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeVS;
			D3D12_SHADER_BYTECODE VS;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypePS;
			D3D12_SHADER_BYTECODE PS;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeRasterizerState;
			D3D12_RASTERIZER_DESC RasterizerState;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeRTVFormats;
			struct D3D12_RT_FORMAT_ARRAY RTVFormats;
		} PipelineStateObject = { 0 };

		PipelineStateObject.ObjectTypepRootSignature = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;
		PipelineStateObject.pRootSignature = DxObjects.RenderPass2RootSignature;

		D3D12_INPUT_ELEMENT_DESC RenderPass2InputElementDescs[] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
		};

		PipelineStateObject.ObjectTypeInputLayout = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT;
		PipelineStateObject.InputLayout.NumElements = ARRAYSIZE(RenderPass2InputElementDescs);
		PipelineStateObject.InputLayout.pInputElementDescs = RenderPass2InputElementDescs;

		PipelineStateObject.ObjectTypeVS = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS;
		PipelineStateObject.VS.pShaderBytecode = VertexShaderBytecode;
		PipelineStateObject.VS.BytecodeLength = VertexShaderSize;

		PipelineStateObject.ObjectTypePS = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS;
		PipelineStateObject.PS.pShaderBytecode = PixelShaderBytecode;
		PipelineStateObject.PS.BytecodeLength = PixelShaderSize;

		PipelineStateObject.ObjectTypeRasterizerState = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER;
		PipelineStateObject.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		PipelineStateObject.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
		PipelineStateObject.RasterizerState.FrontCounterClockwise = FALSE;
		PipelineStateObject.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
		PipelineStateObject.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
		PipelineStateObject.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
		PipelineStateObject.RasterizerState.DepthClipEnable = TRUE;
		PipelineStateObject.RasterizerState.MultisampleEnable = FALSE;
		PipelineStateObject.RasterizerState.AntialiasedLineEnable = FALSE;
		PipelineStateObject.RasterizerState.ForcedSampleCount = 0;
		PipelineStateObject.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

		PipelineStateObject.ObjectTypeRTVFormats = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;
		PipelineStateObject.RTVFormats.RTFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		PipelineStateObject.RTVFormats.NumRenderTargets = 1;

		D3D12_PIPELINE_STATE_STREAM_DESC PsoStreamDesc = { 0 };
		PsoStreamDesc.SizeInBytes = sizeof(PipelineStateObject);
		PsoStreamDesc.pPipelineStateSubobjectStream = &PipelineStateObject;

		THROW_ON_FAIL(ID3D12Device10_CreatePipelineState(Device, &PsoStreamDesc, &IID_ID3D12PipelineState, &DxObjects.RenderPass2PSO));

		THROW_ON_FALSE(UnmapViewOfFile(VertexShaderBytecode));
		THROW_ON_FALSE(CloseHandle(VertexShaderFileMap));
		THROW_ON_FALSE(CloseHandle(VertexShaderFile));

		THROW_ON_FALSE(UnmapViewOfFile(PixelShaderBytecode));
		THROW_ON_FALSE(CloseHandle(PixelShaderFileMap));
		THROW_ON_FALSE(CloseHandle(PixelShaderFile));
	}

	THROW_ON_FAIL(ID3D12Device10_CreateCommandList(Device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, DxObjects.CommandAllocators[DxObjects.FrameIndex], NULL, &IID_ID3D12GraphicsCommandList, &DxObjects.CommandList));
	THROW_ON_FAIL(ID3D12GraphicsCommandList_SetName(DxObjects.CommandList, L"Command List"));

	{
		static const UINT CONSTANT_BUFFER_SIZE = sizeof(struct SceneConstantBuffer);

		{
			D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
			HeapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
			HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
			HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

			D3D12_RESOURCE_DESC ResourceDesc = { 0 };
			ResourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			ResourceDesc.Alignment = 0;
			ResourceDesc.Width = CONSTANT_BUFFER_SIZE * BUFFER_COUNT;
			ResourceDesc.Height = 1;
			ResourceDesc.DepthOrArraySize = 1;
			ResourceDesc.MipLevels = 1;
			ResourceDesc.Format = DXGI_FORMAT_UNKNOWN;
			ResourceDesc.SampleDesc.Count = 1;
			ResourceDesc.SampleDesc.Quality = 0;
			ResourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			ResourceDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource(
				Device,
				&HeapProperties,
				D3D12_HEAP_FLAG_NONE,
				&ResourceDesc,
				D3D12_RESOURCE_STATE_GENERIC_READ,
				NULL,
				&IID_ID3D12Resource,
				&DxObjects.ConstantBuffer));
		}

		// Describe and create a constant buffer view.
		D3D12_CONSTANT_BUFFER_VIEW_DESC CbvDesc = { 0 };
		CbvDesc.BufferLocation = ID3D12Resource_GetGPUVirtualAddress(DxObjects.ConstantBuffer);
		CbvDesc.SizeInBytes = CONSTANT_BUFFER_SIZE;

		D3D12_CPU_DESCRIPTOR_HANDLE CbHandle = DxObjects.CbSrvCpuHandle;

		for (int i = 0; i < BUFFER_COUNT; i++)
		{
			ID3D12Device10_CreateConstantBufferView(Device, &CbvDesc, CbHandle);

			CbvDesc.BufferLocation += CONSTANT_BUFFER_SIZE;
			CbHandle.ptr += DxObjects.CbSrvDescriptorSize;
		}

		// Map and initialize the constant buffer. We don't unmap this until the
		// app closes. Keeping things mapped for the lifetime of the resource is okay.
		THROW_ON_FAIL(ID3D12Resource_Map(DxObjects.ConstantBuffer, 0, NULL, &DxObjects.CbSrvDataBegin));
	}

	// Create the vertex buffer for render pass 1.
	{
		// Define the geometry for a triangle.
		static const struct Vertex TriangleVertices[] =
		{
			{ { 0.0f, 0.5f , 0.0f }, { 0.8f, 0.8f, 0.0f, 1.0f } },
			{ { 0.5f, -0.5f , 0.0f }, { 0.0f, 0.8f, 0.8f, 1.0f } },
			{ { -0.5f, -0.5f , 0.0f }, { 0.8f, 0.0f, 0.8f, 1.0f } }
		};

		// Note: using upload heaps to transfer static data like vert buffers is not 
		// recommended. Every time the GPU needs it, the upload heap will be marshalled 
		// over. Please read up on Default Heap usage. An upload heap is used here for 
		// code simplicity and because there are very few verts to actually transfer.
		{
			D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
			HeapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
			HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
			HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

			D3D12_RESOURCE_DESC ResourceDesc = { 0 };
			ResourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			ResourceDesc.Alignment = 0;
			ResourceDesc.Width = sizeof(TriangleVertices);
			ResourceDesc.Height = 1;
			ResourceDesc.DepthOrArraySize = 1;
			ResourceDesc.MipLevels = 1;
			ResourceDesc.Format = DXGI_FORMAT_UNKNOWN;
			ResourceDesc.SampleDesc.Count = 1;
			ResourceDesc.SampleDesc.Quality = 0;
			ResourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			ResourceDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource(
				Device,
				&HeapProperties,
				D3D12_HEAP_FLAG_NONE,
				&ResourceDesc,
				D3D12_RESOURCE_STATE_GENERIC_READ,
				NULL,
				&IID_ID3D12Resource,
				&DxObjects.RenderPass1VertexBuffer));
		}

		{
			void* MappedData;
			THROW_ON_FAIL(ID3D12Resource_Map(DxObjects.RenderPass1VertexBuffer, 0, NULL, &MappedData));
			memcpy(MappedData, TriangleVertices, sizeof(TriangleVertices));
			ID3D12Resource_Unmap(DxObjects.RenderPass1VertexBuffer, 0, NULL);
		}

		DxObjects.RenderPass1VertexBufferView.BufferLocation = ID3D12Resource_GetGPUVirtualAddress(DxObjects.RenderPass1VertexBuffer);
		DxObjects.RenderPass1VertexBufferView.StrideInBytes = sizeof(struct Vertex);
		DxObjects.RenderPass1VertexBufferView.SizeInBytes = sizeof(TriangleVertices);
	}

	THROW_ON_FAIL(ID3D12GraphicsCommandList_Close(DxObjects.CommandList));
	ID3D12CommandQueue_ExecuteCommandLists(DxObjects.CommandQueue, 1, &DxObjects.CommandList);

	DxObjects.FenceValues[0] = 0;
	DxObjects.FenceValues[1] = 0;

	THROW_ON_FAIL(ID3D12Device10_CreateFence(Device, DxObjects.FenceValues[DxObjects.FrameIndex], D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, &DxObjects.Fence));
	DxObjects.FenceValues[DxObjects.FrameIndex]++;

	DxObjects.FenceEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
	VALIDATE_HANDLE(DxObjects.FenceEvent);

	WaitForPreviousFrame(&DxObjects);

	THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)WindowProc) != 0);

	DispatchMessageW(&(MSG) {
		.hwnd = Window,
		.message = WM_INIT,
		.wParam = (WPARAM)&DxObjects,
		.lParam = 0
	});

	GetClientRect(Window, &WindowRect);

	DispatchMessageW(&(MSG) {
		.hwnd = Window,
		.message = WM_SIZE,
		.wParam = SIZE_RESTORED,
		.lParam = MAKELONG(WindowRect.right - WindowRect.left, WindowRect.bottom - WindowRect.top)
	});

	MSG Message = { 0 };
	while (Message.message != WM_QUIT)
	{
		if (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&Message);
			DispatchMessageW(&Message);
		}
	}

	WaitForPreviousFrame(&DxObjects);

	CloseHandle(DxObjects.FenceEvent);

	return Message.wParam;
}

LRESULT CALLBACK PreInitProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
	switch (Message)
	{
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, Message, wParam, lParam);
	}
	return 0;
}

LRESULT CALLBACK IdleProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
	switch (Message)
	{
	case WM_PAINT:
		Sleep(25);
		break;
	case WM_SIZE:
		if (wParam == SIZE_RESTORED)
			THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)WindowProc) != 0);
		break;
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, Message, wParam, lParam);
	}
	return 0;
}

LRESULT CALLBACK WindowProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
	static bool bLeftMouseButtonDown = false;

	static float MousePosition[2] = { 0 };

	static struct
	{
		D3D12_VIEWPORT Viewport;
		D3D12_RECT ScissorRect;

		UINT WindowWidth;
		UINT WindowHeight;
		float AspectRatio;

	} WindowDetails = { 0 };

	bool bFullscreen = false;

	static int RenderMode = 1;

	static struct DxObjects* restrict DxObjects = NULL;

	switch (Message)
	{
	case WM_INIT:
	{
		DxObjects = ((struct DxObjects*)wParam);

		WindowDetails.Viewport.TopLeftX = 0.0f;
		WindowDetails.Viewport.TopLeftY = 0.0f;

		WindowDetails.ScissorRect.left = 0;
		WindowDetails.ScissorRect.top = 0;
	}
	break;
	case WM_KEYDOWN:
		switch (wParam)
		{
		case '1':
		case '2':
		case '3':
		case '4':
		case '5':
		case '6':
		case '7':
		case '8':
		case '9':
			RenderMode = wParam - '0';
			break;
		default:
			break;
		}
		break;

	case WM_SYSKEYDOWN:
		if ((wParam == VK_RETURN) && (lParam & (1 << 29)))
		{
			bFullscreen = !bFullscreen;

			if (bFullscreen)
			{
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_EXSTYLE, WS_EX_TOPMOST) != 0);
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_STYLE, 0) != 0);
			}
			else
			{
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_STYLE, WS_OVERLAPPEDWINDOW) != 0);
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_EXSTYLE, 0) != 0);
			}

			THROW_ON_FALSE(ShowWindow(Window, SW_SHOWMAXIMIZED));
		}
		break;

	case WM_PAINT:
		{
			struct SceneConstantBuffer ConstantBufferData = { 0 };
			glm_ortho_default_s_lh_no(WindowDetails.AspectRatio, 1.0f, ConstantBufferData.orthProjMatrix);
			ConstantBufferData.renderingMode = RenderMode;
			ConstantBufferData.laneSize = DxObjects->WaveIntrinsicsSupport;
			ConstantBufferData.time = 0;
			ConstantBufferData.mousePosition[0] = MousePosition[0];
			ConstantBufferData.mousePosition[1] = MousePosition[1];
			ConstantBufferData.resolution[0] = WindowDetails.WindowWidth;
			ConstantBufferData.resolution[1] = WindowDetails.WindowHeight;

			memcpy(DxObjects->CbSrvDataBegin + (sizeof(struct SceneConstantBuffer) * DxObjects->FrameIndex), &ConstantBufferData, sizeof(struct SceneConstantBuffer)); // Copy to the constant buffer for the current frame.
		}
		//time += 0.1f;
			
		// Render Pass 1. Render the scene (triangle) to an intermediate texture.
		// Render Pass 2. Compose the intermediate texture from render pass1 and UI layer together.

		// Command list allocators can only be reset when the associated 
		// command lists have finished execution on the GPU; apps should use 
		// fences to determine GPU execution progress.
		THROW_ON_FAIL(ID3D12CommandAllocator_Reset(DxObjects->CommandAllocators[DxObjects->FrameIndex]));

		// However, when ExecuteCommandList() is called on a particular command 
		// list, that command list can then be reset at any time and must be before 
		// re-recording.
		THROW_ON_FAIL(ID3D12GraphicsCommandList_Reset(DxObjects->CommandList, DxObjects->CommandAllocators[DxObjects->FrameIndex], DxObjects->RenderPass1PSO));

		// Render Pass 1: Render the scene (triangle) to an intermediate texture.
		// Set necessary state.
		ID3D12GraphicsCommandList_SetGraphicsRootSignature(DxObjects->CommandList, DxObjects->RenderPass1RootSignature);
		ID3D12GraphicsCommandList_SetDescriptorHeaps(DxObjects->CommandList, 1, &DxObjects->CbSrvHeap);

		ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(DxObjects->CommandList, 0, DxObjects->CbSrvGpuHandle);

		ID3D12GraphicsCommandList_RSSetViewports(DxObjects->CommandList, 1, &WindowDetails.Viewport);
		ID3D12GraphicsCommandList_RSSetScissorRects(DxObjects->CommandList, 1, &WindowDetails.ScissorRect);

		{
			D3D12_RESOURCE_BARRIER ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			ResourceBarrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
			ResourceBarrier.Transition.pResource = DxObjects->RenderPass1RenderTargets;
			ResourceBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			ResourceBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
			ResourceBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
			ID3D12GraphicsCommandList_ResourceBarrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		{
			D3D12_CPU_DESCRIPTOR_HANDLE RenderPass1RtvHandle = DxObjects->RtvCpuHandle;
			RenderPass1RtvHandle.ptr += 2 * DxObjects->RtvDescriptorSize;
			
			ID3D12GraphicsCommandList_OMSetRenderTargets(DxObjects->CommandList, 1, &RenderPass1RtvHandle, FALSE, NULL);

			ID3D12GraphicsCommandList_ClearRenderTargetView(DxObjects->CommandList, RenderPass1RtvHandle, ((float[4]){0}), 0, NULL);
		}

		ID3D12GraphicsCommandList_IASetPrimitiveTopology(DxObjects->CommandList, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ID3D12GraphicsCommandList_IASetVertexBuffers(DxObjects->CommandList, 0, 1, &DxObjects->RenderPass1VertexBufferView);
		ID3D12GraphicsCommandList_DrawInstanced(DxObjects->CommandList, 3, 1, 0, 0);

		{
			D3D12_RESOURCE_BARRIER ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			ResourceBarrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
			ResourceBarrier.Transition.pResource = DxObjects->RenderPass1RenderTargets;
			ResourceBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			ResourceBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
			ResourceBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
			ID3D12GraphicsCommandList_ResourceBarrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		// Render Pass 2: Merge UI layer and the intermediate texture from render pass 1 together.
		ID3D12GraphicsCommandList_SetPipelineState(DxObjects->CommandList, DxObjects->RenderPass2PSO);
		ID3D12GraphicsCommandList_SetGraphicsRootSignature(DxObjects->CommandList, DxObjects->RenderPass2RootSignature);
		
		{
			D3D12_GPU_DESCRIPTOR_HANDLE gpuCbvDescriptorHandle = DxObjects->CbSrvGpuHandle;
			gpuCbvDescriptorHandle.ptr += DxObjects->FrameIndex * DxObjects->CbSrvDescriptorSize;

			ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(DxObjects->CommandList, 0, gpuCbvDescriptorHandle);
		}
		
		{
			D3D12_GPU_DESCRIPTOR_HANDLE gpuCbvDescriptorHandle = DxObjects->CbSrvGpuHandle;
			gpuCbvDescriptorHandle.ptr += BUFFER_COUNT * DxObjects->CbSrvDescriptorSize;
			
			ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(DxObjects->CommandList, 1, gpuCbvDescriptorHandle);
		}
		
		ID3D12GraphicsCommandList_RSSetViewports(DxObjects->CommandList, 1, &WindowDetails.Viewport);
		ID3D12GraphicsCommandList_RSSetScissorRects(DxObjects->CommandList, 1, &WindowDetails.ScissorRect);

		{
			D3D12_RESOURCE_BARRIER ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			ResourceBarrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
			ResourceBarrier.Transition.pResource = DxObjects->RenderPass2RenderTargets[DxObjects->FrameIndex];
			ResourceBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			ResourceBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
			ResourceBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
			ID3D12GraphicsCommandList_ResourceBarrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		{
			D3D12_CPU_DESCRIPTOR_HANDLE pass2RtvHandle = DxObjects->RtvCpuHandle;
			pass2RtvHandle.ptr += DxObjects->FrameIndex * DxObjects->RtvDescriptorSize;
			ID3D12GraphicsCommandList_OMSetRenderTargets(DxObjects->CommandList, 1, &pass2RtvHandle, FALSE, NULL);

			ID3D12GraphicsCommandList_ClearRenderTargetView(DxObjects->CommandList, pass2RtvHandle, ((float[]) { 0, 0, 0, 0 }), 0, NULL);
		}

		ID3D12GraphicsCommandList_IASetPrimitiveTopology(DxObjects->CommandList, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ID3D12GraphicsCommandList_IASetVertexBuffers(DxObjects->CommandList, 0, 1, &DxObjects->RenderPass2VertexBufferView);
		ID3D12GraphicsCommandList_DrawInstanced(DxObjects->CommandList, 6, 2, 0, 0);

		{
			D3D12_RESOURCE_BARRIER ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			ResourceBarrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
			ResourceBarrier.Transition.pResource = DxObjects->RenderPass2RenderTargets[DxObjects->FrameIndex];
			ResourceBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			ResourceBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
			ResourceBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
			ID3D12GraphicsCommandList_ResourceBarrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		THROW_ON_FAIL(ID3D12GraphicsCommandList_Close(DxObjects->CommandList));

		ID3D12CommandQueue_ExecuteCommandLists(DxObjects->CommandQueue, 1, &DxObjects->CommandList);

		THROW_ON_FAIL(IDXGISwapChain3_Present(DxObjects->SwapChain, 1, 0));

		{
			// Schedule a Signal command in the queue.
			const UINT64 currentFenceValue = DxObjects->FenceValues[DxObjects->FrameIndex];
			THROW_ON_FAIL(ID3D12CommandQueue_Signal(DxObjects->CommandQueue, DxObjects->Fence, currentFenceValue));

			// Update the frame index.
			DxObjects->FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects->SwapChain);

			// If the next frame is not ready to be rendered yet, wait until it is ready.
			if (ID3D12Fence_GetCompletedValue(DxObjects->Fence) < DxObjects->FenceValues[DxObjects->FrameIndex])
			{
				THROW_ON_FAIL(ID3D12Fence_SetEventOnCompletion(DxObjects->Fence, DxObjects->FenceValues[DxObjects->FrameIndex], DxObjects->FenceEvent));
				WaitForSingleObjectEx(DxObjects->FenceEvent, INFINITE, FALSE);
			}

			// Set the fence value for the next frame.
			DxObjects->FenceValues[DxObjects->FrameIndex] = currentFenceValue + 1;
		}
		break;

	case WM_SIZE:
		{
			if (wParam == SIZE_MINIMIZED)
			{
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)IdleProc) != 0);
				break;
			}

			if (WindowDetails.WindowWidth == LOWORD(lParam) && WindowDetails.WindowHeight == HIWORD(lParam))
				break;

			WindowDetails.WindowWidth = LOWORD(lParam);
			WindowDetails.WindowHeight = HIWORD(lParam);
			WindowDetails.AspectRatio = (float)WindowDetails.WindowWidth / (float)WindowDetails.WindowHeight;

			MousePosition[0] = WindowDetails.WindowWidth * 0.5f;
			MousePosition[1] = WindowDetails.WindowHeight * 0.5f;

			WindowDetails.Viewport.Width = WindowDetails.WindowWidth;
			WindowDetails.Viewport.Height = WindowDetails.WindowHeight;

			WindowDetails.ScissorRect.right = WindowDetails.WindowWidth;
			WindowDetails.ScissorRect.bottom = WindowDetails.WindowHeight;

			WaitForPreviousFrame(DxObjects);

			if(DxObjects->RenderPass1RenderTargets)
				THROW_ON_FAIL(ID3D12Resource_Release(DxObjects->RenderPass1RenderTargets));

			for (int i = 0; i < BUFFER_COUNT; i++)
			{
				if(DxObjects->RenderPass2RenderTargets[i])
					THROW_ON_FAIL(ID3D12Resource_Release(DxObjects->RenderPass2RenderTargets[i]));
				DxObjects->FenceValues[i] = DxObjects->FenceValues[DxObjects->FrameIndex];
			}

			THROW_ON_FAIL(IDXGISwapChain3_ResizeBuffers(DxObjects->SwapChain, BUFFER_COUNT, WindowDetails.WindowWidth, WindowDetails.WindowHeight, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING));

			DxObjects->FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects->SwapChain);

			// Create the vertex buffer for render pass 2.
			{
				// Define the geometry for a rectangle.
				struct Vertex2 triangleVertices[] =
				{
					{ { -1.0f * WindowDetails.AspectRatio, -1.0f , 0.0f }, { 0.0f, 1.0f } },
					{ { -1.0f * WindowDetails.AspectRatio, 1.0f , 0.0f }, { 0.0f, 0.0f } },
					{ { 1.0f * WindowDetails.AspectRatio, 1.0f , 0.0f }, { 1.0f, 0.0f } },

					{ { -1.0f * WindowDetails.AspectRatio, -1.0f , 0.0f }, { 0.0f, 1.0f } },
					{ { 1.0f * WindowDetails.AspectRatio, 1.0f , 0.0f }, { 1.0f, 0.0f } },
					{ { 1.0f * WindowDetails.AspectRatio, -1.0f , 0.0f }, { 1.0f, 1.0f } }
				};

				// Note: using upload heaps to transfer static data like vert buffers is not 
				// recommended. Every time the GPU needs it, the upload heap will be marshalled 
				// over. Please read up on Default Heap usage. An upload heap is used here for 
				// code simplicity and because there are very few verts to actually transfer.
				{
					D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
					HeapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
					HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
					HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

					D3D12_RESOURCE_DESC ResourceDesc = { 0 };
					ResourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
					ResourceDesc.Alignment = 0;
					ResourceDesc.Width = sizeof(triangleVertices);
					ResourceDesc.Height = 1;
					ResourceDesc.DepthOrArraySize = 1;
					ResourceDesc.MipLevels = 1;
					ResourceDesc.Format = DXGI_FORMAT_UNKNOWN;
					ResourceDesc.SampleDesc.Count = 1;
					ResourceDesc.SampleDesc.Quality = 0;
					ResourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
					ResourceDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

					THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource(
						Device,
						&HeapProperties,
						D3D12_HEAP_FLAG_NONE,
						&ResourceDesc,
						D3D12_RESOURCE_STATE_GENERIC_READ,
						NULL,
						&IID_ID3D12Resource,
						&DxObjects->RenderPass2VertexBuffer));
				}

				{
					void* pVertexDataBegin;
					THROW_ON_FAIL(ID3D12Resource_Map(DxObjects->RenderPass2VertexBuffer, 0, NULL, &pVertexDataBegin));
					memcpy(pVertexDataBegin, triangleVertices, sizeof(triangleVertices));
					ID3D12Resource_Unmap(DxObjects->RenderPass2VertexBuffer, 0, NULL);
				}

				DxObjects->RenderPass2VertexBufferView.BufferLocation = ID3D12Resource_GetGPUVirtualAddress(DxObjects->RenderPass2VertexBuffer);
				DxObjects->RenderPass2VertexBufferView.StrideInBytes = sizeof(struct Vertex2);
				DxObjects->RenderPass2VertexBufferView.SizeInBytes = sizeof(triangleVertices);
			}

			// Create frame resources.
			{
				D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle = DxObjects->RtvCpuHandle;

				// Create a RTV and a command allocator for each frame.
				for (int i = 0; i < BUFFER_COUNT; i++)
				{
					THROW_ON_FAIL(IDXGISwapChain3_GetBuffer(DxObjects->SwapChain, i, &IID_ID3D12Resource, &DxObjects->RenderPass2RenderTargets[i]));
					ID3D12Device10_CreateRenderTargetView(Device, DxObjects->RenderPass2RenderTargets[i], NULL, RtvHandle);
					THROW_ON_FAIL(ID3D12Resource_SetName(DxObjects->RenderPass2RenderTargets[i], L"Render Target"));

					RtvHandle.ptr += DxObjects->RtvDescriptorSize;
				}

				// Create texture resources for render pass1. The first render pass will render the visualizations of wave intrinsics to an intermediate texture. 
				// In render pass 2, it will blend UI layer and this intermediate texture and then use a magifier effect on the blended texture.
				{
					D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
					HeapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
					HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
					HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

					D3D12_RESOURCE_DESC ResourceDesc = { 0 };
					ResourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
					ResourceDesc.Alignment = 0;
					ResourceDesc.Width = WindowDetails.WindowWidth;
					ResourceDesc.Height = WindowDetails.WindowHeight;
					ResourceDesc.DepthOrArraySize = 1;
					ResourceDesc.MipLevels = 1;
					ResourceDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
					ResourceDesc.SampleDesc.Count = 1;
					ResourceDesc.SampleDesc.Quality = 0;
					ResourceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
					ResourceDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

					D3D12_CLEAR_VALUE clearValue = { 0 };
					clearValue.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
					memcpy(clearValue.Color, (float[4]) { 0 }, sizeof(float[4]));

					ID3D12Device10_CreateCommittedResource(
						Device,
						&HeapProperties,
						D3D12_HEAP_FLAG_NONE,
						&ResourceDesc,
						D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
						&clearValue,
						&IID_ID3D12Resource,
						&DxObjects->RenderPass1RenderTargets);
				}

				THROW_ON_FAIL(ID3D12Resource_SetName(DxObjects->RenderPass1RenderTargets, L"RenderPass 1 Render Target"));

				{
					D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle = DxObjects->RtvCpuHandle;
					RtvHandle.ptr += 2 * DxObjects->RtvDescriptorSize; // First two are referencing to swapchain back buffers. 
					ID3D12Device10_CreateRenderTargetView(Device, DxObjects->RenderPass1RenderTargets, NULL, RtvHandle);
				}

				{
					D3D12_CPU_DESCRIPTOR_HANDLE SrvHandle = DxObjects->CbSrvCpuHandle;
					SrvHandle.ptr += BUFFER_COUNT * DxObjects->CbSrvDescriptorSize; // First ones are for constant buffers.
					ID3D12Device10_CreateShaderResourceView(Device, DxObjects->RenderPass1RenderTargets, NULL, SrvHandle);
				}

				WindowDetails.Viewport.Width = WindowDetails.WindowWidth;
				WindowDetails.Viewport.Height = WindowDetails.WindowHeight;

				WindowDetails.ScissorRect.left = 0;
				WindowDetails.ScissorRect.top = 0;
				WindowDetails.ScissorRect.right = WindowDetails.WindowWidth;
				WindowDetails.ScissorRect.bottom = WindowDetails.WindowHeight;
			}
		}
		break;

	case WM_MOUSEMOVE:
		if (wParam == MK_LBUTTON)
		{
			if (bLeftMouseButtonDown)
			{
				MousePosition[0] = LOWORD(lParam);
				MousePosition[1] = HIWORD(lParam);
			}
		}
		break;

	case WM_LBUTTONDOWN:
	{
		bLeftMouseButtonDown = true;
	}
	break;

	case WM_LBUTTONUP:
	{
		bLeftMouseButtonDown = false;
	}
	break;

	case WM_DESTROY:
		PostQuitMessage(0);
		break;

	default:
		return DefWindowProcW(Window, Message, wParam, lParam);

	}

	return 0;
}
