#define WIN32_LEAN_AND_MEAN
#include "theater_fx.h"
#include <d3dcompiler.h>
#include <wrl/client.h>

#pragma comment(lib, "d3dcompiler.lib")
extern FILE* logFile;

namespace theater::fx
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		ComPtr<ID3D12RootSignature> root;
		ComPtr<ID3D12PipelineState> pipeline;
		ComPtr<ID3D12Resource> color;
		ComPtr<ID3D12DescriptorHeap> resources;
		bool failed;

		struct Settings
		{
			float contrast[3], brightness;
			float saturation[3], film;
		};

		constexpr char shader[] = R"(
Texture2D<float4> image : register(t0);
SamplerState linearClamp : register(s0);
cbuffer Controls : register(b0) {
	float3 contrast; float brightness;
	float3 saturation; float film;
};
float4 vs(uint id : SV_VertexID, out float2 uv : TEXCOORD) : SV_Position {
	uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 ps(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target {
	float4 pixel = image.SampleLevel(linearClamp, uv, 0);
	float3 rgb = pixel.rgb;
	if (film) {
		float y = saturate(dot(rgb, float3(.2126, .7152, .0722)));
		float shadow = 1 - smoothstep(.10, .50, y);
		float light = smoothstep(.50, .90, y);
		float3 bands = float3(shadow, 1 - shadow - light, light);
		rgb = lerp(y.xxx, rgb, dot(saturation, bands));
		rgb = (rgb - .5) * dot(contrast, bands) + .5 + brightness;
	}
	return float4(rgb, pixel.a);
}
)";

		bool Compile(const char* entry, const char* profile, ID3DBlob** out)
		{
			ComPtr<ID3DBlob> error;
			HRESULT hr = D3DCompile(shader, sizeof(shader) - 1, "Theater", nullptr, nullptr,
				entry, profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &error);
			if (FAILED(hr) && error && logFile)
				fprintf(logFile, "[theater] %s\n", static_cast<char*>(error->GetBufferPointer()));
			return SUCCEEDED(hr);
		}

		bool Create(ID3D12Device* device, D3D12_RESOURCE_DESC desc)
		{
			if (desc.SampleDesc.Count != 1 || desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D)
				return false;
			ComPtr<ID3DBlob> vs, ps, signature;
			if (!Compile("vs", "vs_5_0", &vs) || !Compile("ps", "ps_5_0", &ps))
				return false;
			D3D12_DESCRIPTOR_RANGE range = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
			D3D12_ROOT_PARAMETER params[2] = {};
			params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			params[0].DescriptorTable = { 1, &range };
			params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			params[1].Constants = { 0, 0, sizeof(Settings) / 4 };
			params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			D3D12_STATIC_SAMPLER_DESC sampler = {};
			sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
			sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			D3D12_ROOT_SIGNATURE_DESC layout = { 2, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE };
			if (FAILED(D3D12SerializeRootSignature(&layout, D3D_ROOT_SIGNATURE_VERSION_1, &signature, nullptr))
				|| FAILED(device->CreateRootSignature(0, signature->GetBufferPointer(),
					signature->GetBufferSize(), IID_PPV_ARGS(&root))))
				return false;
			D3D12_GRAPHICS_PIPELINE_STATE_DESC state = {};
			state.pRootSignature = root.Get();
			state.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
			state.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
			state.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
			state.SampleMask = UINT_MAX;
			state.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
			state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
			state.RasterizerState.DepthClipEnable = TRUE;
			state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			state.NumRenderTargets = 1;
			state.RTVFormats[0] = desc.Format;
			state.SampleDesc.Count = 1;
			if (FAILED(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&pipeline))))
				return false;
			D3D12_HEAP_PROPERTIES heap = {};
			heap.Type = D3D12_HEAP_TYPE_DEFAULT;
			desc.Flags = D3D12_RESOURCE_FLAG_NONE;
			D3D12_DESCRIPTOR_HEAP_DESC srv = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1,
				D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
			if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&color)))
				|| FAILED(device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&resources))))
				return false;
			device->CreateShaderResourceView(color.Get(), nullptr, resources->GetCPUDescriptorHandleForHeapStart());
			return true;
		}

		D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* texture, D3D12_RESOURCE_STATES before,
			D3D12_RESOURCE_STATES after)
		{
			D3D12_RESOURCE_BARRIER result = {};
			result.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			result.Transition = { texture, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after };
			return result;
		}
	}

	void Release()
	{
		resources.Reset();
		color.Reset();
		pipeline.Reset();
		root.Reset();
		failed = false;
	}

	bool Prepare(ID3D12Device* device, ID3D12Resource* buffer)
	{
		if (failed)
			return false;
		if (!resources && !Create(device, buffer->GetDesc()))
		{
			Release();
			failed = true;
			if (logFile)
				fprintf(logFile, "[theater] could not initialize the post-process pass\n");
			return false;
		}
		return true;
	}

	void Draw(ID3D12GraphicsCommandList* list, ID3D12Resource* buffer, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
		const Visuals& v, const D3D12_VIEWPORT* preview)
	{
		// Copy and sample in queue order. Neither the panel nor its cursor is
		// part of this color pass, even when controls are adjusted live.
		const D3D12_RESOURCE_BARRIER copy[] = {
			Transition(buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE),
			Transition(color.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)
		};
		list->ResourceBarrier(2, copy);
		list->CopyResource(color.Get(), buffer);
		const D3D12_RESOURCE_BARRIER sample[] = {
			Transition(buffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
			Transition(color.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
		};
		list->ResourceBarrier(2, sample);
		auto desc = buffer->GetDesc();
		// Scale the entire unmodified source into the editor in the same pass
		// as film grading. Clear only after preserving the game's back buffer.
		const D3D12_VIEWPORT full = { 0, 0, float(desc.Width), float(desc.Height), 0, 1 };
		if (preview)
		{
			const float matte[] = { .045f, .045f, .049f, 1 };
			list->ClearRenderTargetView(rtv, matte, 0, nullptr);
		}
		D3D12_RECT rect = { 0, 0, LONG(desc.Width), LONG(desc.Height) };
		list->RSSetViewports(1, preview ? preview : &full);
		list->RSSetScissorRects(1, &rect);
		list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		list->SetPipelineState(pipeline.Get());
		list->SetGraphicsRootSignature(root.Get());
		ID3D12DescriptorHeap* heaps[] = { resources.Get() };
		list->SetDescriptorHeaps(1, heaps);
		list->SetGraphicsRootDescriptorTable(0, resources->GetGPUDescriptorHandleForHeapStart());
		Settings constants = {};
		memcpy(constants.contrast, v.contrast, sizeof(v.contrast));
		memcpy(constants.saturation, v.saturation, sizeof(v.saturation));
		constants.brightness = v.brightness;
		constants.film = float(v.film);
		list->SetGraphicsRoot32BitConstants(1, sizeof(constants) / 4, &constants, 0);
		list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		list->DrawInstanced(3, 1, 0, 0);
	}
}
