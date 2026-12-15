#pragma once

#include <d3d12.h>

// リソースステート遷移を統一して扱うための補助関数。
//
inline void TransitionResource(
	ID3D12GraphicsCommandList* cmdList,
	ID3D12Resource* resource,
	D3D12_RESOURCE_STATES& currentState,
	D3D12_RESOURCE_STATES newState,
	UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES)
{
	if (!cmdList || !resource) return;
	if (currentState == newState) return;

	D3D12_RESOURCE_BARRIER barrier{};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
	barrier.Transition.pResource = resource;
	barrier.Transition.StateBefore = currentState;
	barrier.Transition.StateAfter = newState;
	barrier.Transition.Subresource = subresource;

	cmdList->ResourceBarrier(1, &barrier);
	currentState = newState;
}
