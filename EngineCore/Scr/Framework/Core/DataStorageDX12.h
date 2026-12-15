#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <memory>
#include <filesystem>
#include <concepts>
#include <type_traits>
#include <utility>
#include <mutex>

struct ID3D12Device;
struct ID3D12CommandQueue;

#include "Framework/Graphics/Device/Dx12Device.h"

template <class DataType>
class DataStorageDX12
{
public:
	DataStorageDX12() = default;
	~DataStorageDX12() { ClearData(true); }

	void ClearData(bool /*force*/)
	{
		std::scoped_lock lock(m_mutex);
		m_datas.clear();
	}

	template <class LoaderFunc>
	std::shared_ptr<DataType> Load(
		std::string_view key,
		LoaderFunc loader)
	{
		const std::string k(key);
		{
			std::scoped_lock lock(m_mutex);
			auto it = m_datas.find(k);
			if (it != m_datas.end())
			{
				return it->second;
			}
		}

		auto data = std::make_shared<DataType>();
		if (!loader(*data))
		{
			return nullptr;
		}

		{
			std::scoped_lock lock(m_mutex);
			auto [it, inserted] = m_datas.emplace(k, data);
			if (!inserted)
			{
				return it->second;
			}
		}
		return data;
	}

	std::shared_ptr<DataType> Get(std::string_view key) const
	{
		std::scoped_lock lock(m_mutex);
		const std::string k(key);
		auto it = m_datas.find(k);
		if (it != m_datas.end())
		{
			return it->second;
		}
		return nullptr;
	}

	template <class Renderer>
	std::shared_ptr<DataType> Load(Renderer& renderer, const std::filesystem::path& path)
	{
		const std::string key = MakeKeyFromPath(path);
		return Load(key, renderer, path);
	}
	std::shared_ptr<DataType> Load(const std::filesystem::path& path)
	{
		auto& devMgr = Dx12Device::Instance();
		return Load(devMgr, path);
	}

	std::shared_ptr<DataType> Load(std::string_view key,
		const std::filesystem::path& path)
	{
		auto& devMgr = Dx12Device::Instance();
		return Load(key, devMgr, path);
	}
	template <class Renderer>
	std::shared_ptr<DataType> Load(std::string_view key, Renderer& renderer, const std::filesystem::path& path)
	{
		const std::string k(key);
		{
			std::scoped_lock lock(m_mutex);
			auto it = m_datas.find(k);
			if (it != m_datas.end())
			{
				return it->second;
			}
		}

		auto* device = GetDevicePtr(renderer);
		auto* queue = GetQueuePtr(renderer);
		if (!device || !queue)
		{
			return nullptr;
		}

		auto data = std::make_shared<DataType>();
		const std::string pathUtf8 = ToUtf8(path);

		bool ok = TryLoadWithDevice(*data, device, queue, pathUtf8);
		if (!ok)
		{
			return nullptr;
		}

		{
			std::scoped_lock lock(m_mutex);
			auto [it, inserted] = m_datas.emplace(k, data);
			if (!inserted)
			{
				return it->second;
			}
		}
		return data;
	}

private:
	template <class Renderer>
	static ID3D12Device* GetDevicePtr(Renderer& r)
	{
		if constexpr (requires { r.GetDevice(); })
		{
			if (r.GetDevice())
			{
				if constexpr (requires { r.GetDevice()->GetDevice(); })
				{
					return r.GetDevice()->GetDevice();
				}
			}
		}
		return Dx12Device::Instance().GetDevice();
	}

	template <class Renderer>
	static ID3D12CommandQueue* GetQueuePtr(Renderer& r)
	{
		if constexpr (requires { r.GetDevice(); })
		{
			if (r.GetDevice())
			{
				if constexpr (requires { r.GetDevice()->GetCommandQueue(); })
				{
					return r.GetDevice()->GetCommandQueue();
				}
			}
		}
		return Dx12Device::Instance().GetCommandQueue();
	}

	static bool TryLoadWithDevice(DataType& d, ID3D12Device* dev, ID3D12CommandQueue* q, const std::string& pathUtf8)
	{
		if constexpr (requires { { d.LoadFromGltf(dev, q, pathUtf8) } -> std::convertible_to<bool>; })
		{
			return d.LoadFromGltf(dev, q, pathUtf8);
		}
		else if constexpr (requires { { d.LoadFromFile(dev, q, pathUtf8) } -> std::convertible_to<bool>; })
		{
			return d.LoadFromFile(dev, q, pathUtf8);
		}
		else if constexpr (requires { { d.Load(pathUtf8) } -> std::convertible_to<bool>; })
		{
			return d.Load(pathUtf8);
		}
		else
		{
			static_assert([] {return false; }(), "DataType には LoadFromGltf / LoadFromFile / Load のいずれかが必要です。");
			return false;
		}
	}

	static std::string ToUtf8(const std::filesystem::path& p)
	{
#if defined(_WIN32)
		auto u8 = p.generic_u8string();
		return std::string(u8.begin(), u8.end());
#else
		return p.generic_string();
#endif
	}

	static std::string MakeKeyFromPath(const std::filesystem::path& p)
	{
		std::error_code ec;
		std::filesystem::path normalized = std::filesystem::absolute(p, ec);
		if (ec) normalized = p;
		normalized = normalized.lexically_normal();
#if defined(_WIN32)
		auto u8 = normalized.generic_u8string();
		std::string key(u8.begin(), u8.end());
		for (char& ch : key)
		{
			const unsigned char c = static_cast<unsigned char>(ch);
			if (c >= 'A' && c <= 'Z') ch = static_cast<char>(c - 'A' + 'a');
		}
		return key;
#else
		return normalized.generic_string();
#endif
	}

private:
	mutable std::mutex m_mutex;
	std::unordered_map<std::string, std::shared_ptr<DataType>> m_datas;
};
