#pragma once

#include <d3d12.h>
#include "theater.h"

namespace theater::fx
{
	// Input is in PRESENT state; Draw leaves the buffer ready for the UI.
	bool Prepare(ID3D12Device* device, ID3D12Resource* buffer);
	void Draw(ID3D12GraphicsCommandList* list, ID3D12Resource* buffer, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
		const Visuals& v, const D3D12_VIEWPORT* preview);
	void Release();
}
