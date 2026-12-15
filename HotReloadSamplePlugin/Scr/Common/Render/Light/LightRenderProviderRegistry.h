#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Shader/StandardShader/StandardShader.h"

namespace ECS::LightRender
{
	struct RuntimeBinding
	{
		int* slot = nullptr;
		std::string* status = nullptr;
		std::string appliedStatus;
		std::string shadowDroppedStatus;
		std::string rejectedStatus;
	};

	struct LightSubmission
	{
		PointLight light{};
		int priority = 0;
		float distanceSq = 0.0f;
		// sys_Light が枠を割り振る直前に設定する（照らす範囲がカメラの視錐台に入るか）。Provider は触らなくてよい。
		bool affectsView = true;
		RuntimeBinding runtime{};
	};

	struct ZoneSubmission
	{
		LocalEnvironmentZone zone{};
		int priority = 0;
		float distanceSq = 0.0f;
		RuntimeBinding runtime{};
	};

	struct CollectContext
	{
		bool editorPreview = false;
		bool resetRuntimeCounters = false;
		bool hasCamera = false;
		DirectX::XMFLOAT3 cameraPosition{};
	};

	using Provider = void(*)(
		World& world,
		const CollectContext& context,
		std::vector<LightSubmission>& lights,
		std::vector<ZoneSubmission>& zones);

	struct ProviderEntry
	{
		std::string key;
		Provider provider = nullptr;
	};

	inline std::vector<ProviderEntry>& Providers()
	{
		static std::vector<ProviderEntry> providers;
		return providers;
	}

	inline void RegisterOrReplaceProvider(std::string_view key, Provider provider)
	{
		if (key.empty() || !provider) return;

		auto& providers = Providers();
		const auto it = std::find_if(providers.begin(), providers.end(),
			[&](const ProviderEntry& entry) { return entry.key == key; });
		if (it != providers.end())
		{
			it->provider = provider;
			return;
		}

		providers.push_back(ProviderEntry{ std::string(key), provider });
	}

	inline void CollectProviders(
		World& world,
		const CollectContext& context,
		std::vector<LightSubmission>& lights,
		std::vector<ZoneSubmission>& zones)
	{
		// Copy the entries so a provider can safely replace its registration during hot reload.
		const auto providers = Providers();
		for (const ProviderEntry& entry : providers)
		{
			if (entry.provider) entry.provider(world, context, lights, zones);
		}
	}
}
