#include "Pch.h"
#include "Model.h"
#include "Framework/Core/Logger.h"

#include <type_traits>
#include <condition_variable>

#include "Framework/Asset/AssetMeta.h"
#include "Framework/Platform/Win32PathUtils.h"

using namespace DirectX;

namespace

{
	constexpr float kU8NormalizedMax = 255.0f;
	constexpr float kU16NormalizedMax = 65535.0f;
	constexpr float kMinBoneWeightSum = 0.00001f;
	constexpr int kCubicSplineValueOffset = 1;

	const tinygltf::Value* FindGltfExtension(const tinygltf::Material& mat, const char* extensionName)
	{
		auto it = mat.extensions.find(extensionName);
		if (it == mat.extensions.end()) return nullptr;
		return &it->second;
	}

	bool ReadGltfExtensionNumber(const tinygltf::Material& mat, const char* extensionName, const char* propertyName, double& outValue)
	{
		const tinygltf::Value* ext = FindGltfExtension(mat, extensionName);
		if (!ext || !ext->IsObject() || !ext->Has(propertyName)) return false;

		const tinygltf::Value& value = ext->Get(propertyName);
		if (!value.IsNumber()) return false;

		outValue = value.GetNumberAsDouble();
		return true;
	}

	float ClampFloat(float value, float minValue, float maxValue)
	{
		return (std::max)(minValue, (std::min)(value, maxValue));
	}

	// VEC3 POSITION の accessor min/max を取得できる場合は使う。
	// 多くのglTFに含まれており、全頂点を変換せずに境界を更新できる。
	bool TryGetAccessorMinMaxVec3(const tinygltf::Model& model, int accessorIndex, DirectX::XMFLOAT3& outMin, DirectX::XMFLOAT3& outMax)
	{
		if (accessorIndex < 0 || accessorIndex >= (int)model.accessors.size()) return false;
		const auto& acc = model.accessors[accessorIndex];
		if (acc.minValues.size() < 3 || acc.maxValues.size() < 3) return false;

		outMin = DirectX::XMFLOAT3((float)acc.minValues[0], (float)acc.minValues[1], (float)acc.minValues[2]);
		outMax = DirectX::XMFLOAT3((float)acc.maxValues[0], (float)acc.maxValues[1], (float)acc.maxValues[2]);
		return true;
	}

	void ExpandAabbByTransformedBox(DirectX::XMFLOAT3& aabbMin, DirectX::XMFLOAT3& aabbMax, const DirectX::XMFLOAT3& bmin, const DirectX::XMFLOAT3& bmax, const DirectX::XMMATRIX& transform)
	{
		const DirectX::XMFLOAT3 corners[8] =
		{
			{ bmin.x, bmin.y, bmin.z },
			{ bmax.x, bmin.y, bmin.z },
			{ bmin.x, bmax.y, bmin.z },
			{ bmax.x, bmax.y, bmin.z },
			{ bmin.x, bmin.y, bmax.z },
			{ bmax.x, bmin.y, bmax.z },
			{ bmin.x, bmax.y, bmax.z },
			{ bmax.x, bmax.y, bmax.z },
		};

		for (const auto& p : corners)
		{
			DirectX::XMVECTOR v = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&p), transform);
			DirectX::XMFLOAT3 wp{};
			DirectX::XMStoreFloat3(&wp, v);

			aabbMin.x = (std::min)(aabbMin.x, wp.x);
			aabbMin.y = (std::min)(aabbMin.y, wp.y);
			aabbMin.z = (std::min)(aabbMin.z, wp.z);

			aabbMax.x = (std::max)(aabbMax.x, wp.x);
			aabbMax.y = (std::max)(aabbMax.y, wp.y);
			aabbMax.z = (std::max)(aabbMax.z, wp.z);
		}
	}
	using namespace DirectX;

	XMFLOAT4X4 IdentityFloat4x4()
	{
		XMFLOAT4X4 m;
		XMStoreFloat4x4(&m, XMMatrixIdentity());
		return m;
	}

	// 行列を Transform に分解する。
	void DecomposeMatrix(const XMMATRIX& m, Transform& out)
	{
		XMVECTOR scaleV, rotQ, transV;
		if (!XMMatrixDecompose(&scaleV, &rotQ, &transV, m))
		{
			out.position = XMFLOAT3(0, 0, 0);
			out.rotation = XMFLOAT3(0, 0, 0);
			out.scale = XMFLOAT3(1, 1, 1);
			return;
		}

		XMStoreFloat3(&out.position, transV);
		XMStoreFloat3(&out.scale, scaleV);

		// クォータニオンを roll/pitch/yaw に戻す。Transform::ToMatrix のRPY順に合わせる。
		XMFLOAT4 q;
		XMStoreFloat4(&q, rotQ);

		float ysqr = q.y * q.y;

		float t0 = +2.0f * (q.w * q.x + q.y * q.z);
		float t1 = +1.0f - 2.0f * (q.x * q.x + ysqr);
		float roll = std::atan2(t0, t1);

		float t2 = +2.0f * (q.w * q.y - q.z * q.x);
		t2 = (t2 > 1.0f) ? 1.0f : t2;
		t2 = (t2 < -1.0f) ? -1.0f : t2;
		float pitch = std::asin(t2);

		float t3 = +2.0f * (q.w * q.z + q.x * q.y);
		float t4 = +1.0f - 2.0f * (ysqr + q.z * q.z);
		float yaw = std::atan2(t3, t4);

		out.rotation = XMFLOAT3(roll, pitch, yaw);
	}

	std::string GetDirectory(const std::string& path)
	{
		size_t p = path.find_last_of("/\\");
		return (p == std::string::npos) ? std::string() : path.substr(0, p + 1);
	}

	// ======== 頂点アクセサ読み取り ==========

	const uint8_t* AccessorElemPtr(
		const tinygltf::Model& model,
		const tinygltf::Accessor& acc,
		size_t index)
	{
		if (index >= acc.count)
		{
			return nullptr;
		}

		if (acc.bufferView < 0 || acc.bufferView >= (int)model.bufferViews.size())
		{
			return nullptr;
		}
		const auto& bv = model.bufferViews[acc.bufferView];

		if (bv.buffer < 0 || bv.buffer >= (int)model.buffers.size())
		{
			return nullptr;
		}
		const auto& buf = model.buffers[bv.buffer];

		const size_t elemSize =
			size_t(tinygltf::GetNumComponentsInType(acc.type)) *
			size_t(tinygltf::GetComponentSizeInBytes(acc.componentType));

		if (elemSize == 0)
		{
			return nullptr;
		}

		int stride = acc.ByteStride(bv);
		if (stride <= 0)
		{
			stride = (int)elemSize;
		}

		const size_t offset =
			size_t(bv.byteOffset) +
			size_t(acc.byteOffset) +
			index * size_t(stride);

		if (offset + elemSize > buf.data.size())
		{
			return nullptr;
		}

		return buf.data.data() + offset;
	}

	bool ReadVec3f(const tinygltf::Model& model, int accessorIndex,
		std::vector<XMFLOAT3>& out)
	{
		if (accessorIndex < 0) return false;
		if (accessorIndex >= (int)model.accessors.size()) return false;

		const auto& acc = model.accessors[accessorIndex];
		if (acc.type != TINYGLTF_TYPE_VEC3 ||
			acc.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT)
		{
			return false;
		}

		out.resize(acc.count);
		for (size_t i = 0; i < acc.count; ++i)
		{
			const float* p =
				reinterpret_cast<const float*>(AccessorElemPtr(model, acc, i));
			if (!p) return false;
			out[i] = XMFLOAT3(p[0], p[1], p[2]);
		}
		return true;
	}

	bool ReadVec2f(const tinygltf::Model& model, int accessorIndex,
		std::vector<XMFLOAT2>& out)
	{
		if (accessorIndex < 0) return false;
		if (accessorIndex >= (int)model.accessors.size()) return false;

		const auto& acc = model.accessors[accessorIndex];
		if (acc.type != TINYGLTF_TYPE_VEC2 ||
			acc.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT)
		{
			return false;
		}

		out.resize(acc.count);
		for (size_t i = 0; i < acc.count; ++i)
		{
			const float* p =
				reinterpret_cast<const float*>(AccessorElemPtr(model, acc, i));
			if (!p) return false;
			out[i] = XMFLOAT2(p[0], p[1]);
		}
		return true;
	}

	DirectX::XMFLOAT4 MakeFallbackTangent(const DirectX::XMFLOAT3& normal)
	{
		using namespace DirectX;
		XMVECTOR n = XMVector3Normalize(XMLoadFloat3(&normal));
		XMVECTOR up = (std::fabs(XMVectorGetY(n)) < 0.999f)
			? XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)
			: XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
		XMVECTOR t = XMVector3Normalize(XMVector3Cross(up, n));

		DirectX::XMFLOAT3 out{};
		XMStoreFloat3(&out, t);
		return DirectX::XMFLOAT4(out.x, out.y, out.z, 1.0f);
	}

	void ComputeTangentsForSimpleMesh(std::vector<SimpleVertex>& vertices, const std::vector<uint32_t>& indices)
	{
		using namespace DirectX;

		if (vertices.empty())
		{
			return;
		}

		std::vector<XMVECTOR> tangentAccum(vertices.size(), XMVectorZero());
		std::vector<XMVECTOR> bitangentAccum(vertices.size(), XMVectorZero());

		auto accumulateTriangle = [&](uint32_t ia, uint32_t ib, uint32_t ic)
		{
			if (ia >= vertices.size() || ib >= vertices.size() || ic >= vertices.size())
			{
				return;
			}

			const XMFLOAT3& p0f = vertices[ia].position;
			const XMFLOAT3& p1f = vertices[ib].position;
			const XMFLOAT3& p2f = vertices[ic].position;
			const XMFLOAT2& uv0 = vertices[ia].texcoord;
			const XMFLOAT2& uv1 = vertices[ib].texcoord;
			const XMFLOAT2& uv2 = vertices[ic].texcoord;

			XMVECTOR p0 = XMLoadFloat3(&p0f);
			XMVECTOR p1 = XMLoadFloat3(&p1f);
			XMVECTOR p2 = XMLoadFloat3(&p2f);

			XMVECTOR e1 = XMVectorSubtract(p1, p0);
			XMVECTOR e2 = XMVectorSubtract(p2, p0);

			const float du1 = uv1.x - uv0.x;
			const float dv1 = uv1.y - uv0.y;
			const float du2 = uv2.x - uv0.x;
			const float dv2 = uv2.y - uv0.y;

			const float denom = du1 * dv2 - du2 * dv1;
			if (std::fabs(denom) < 1.0e-8f)
			{
				return;
			}

			const float inv = 1.0f / denom;
			XMVECTOR tangent = XMVectorScale(XMVectorSubtract(XMVectorScale(e1, dv2), XMVectorScale(e2, dv1)), inv);
			XMVECTOR bitangent = XMVectorScale(XMVectorSubtract(XMVectorScale(e2, du1), XMVectorScale(e1, du2)), inv);
			tangent = XMVectorSetW(tangent, 0.0f);
			bitangent = XMVectorSetW(bitangent, 0.0f);

			tangentAccum[ia] = XMVectorAdd(tangentAccum[ia], tangent);
			tangentAccum[ib] = XMVectorAdd(tangentAccum[ib], tangent);
			tangentAccum[ic] = XMVectorAdd(tangentAccum[ic], tangent);

			bitangentAccum[ia] = XMVectorAdd(bitangentAccum[ia], bitangent);
			bitangentAccum[ib] = XMVectorAdd(bitangentAccum[ib], bitangent);
			bitangentAccum[ic] = XMVectorAdd(bitangentAccum[ic], bitangent);
		};

		if (indices.size() >= 3)
		{
			for (size_t i = 0; i + 2 < indices.size(); i += 3)
			{
				accumulateTriangle(indices[i], indices[i + 1], indices[i + 2]);
			}
		}
		else
		{
			for (uint32_t i = 0; i + 2 < static_cast<uint32_t>(vertices.size()); i += 3)
			{
				accumulateTriangle(i, i + 1, i + 2);
			}
		}

		for (size_t i = 0; i < vertices.size(); ++i)
		{
			XMVECTOR n = XMLoadFloat3(&vertices[i].normal);
			if (XMVectorGetX(XMVector3LengthSq(n)) < 1.0e-8f)
			{
				vertices[i].normal = XMFLOAT3(0.0f, 1.0f, 0.0f);
				n = XMLoadFloat3(&vertices[i].normal);
			}
			n = XMVector3Normalize(n);

			XMVECTOR t = tangentAccum[i];
			t = XMVectorSubtract(t, XMVectorScale(n, XMVectorGetX(XMVector3Dot(n, t))));

			if (XMVectorGetX(XMVector3LengthSq(t)) < 1.0e-8f)
			{
				vertices[i].tangent = MakeFallbackTangent(vertices[i].normal);
				continue;
			}

			t = XMVector3Normalize(t);
			XMVECTOR b = bitangentAccum[i];
			b = XMVectorSubtract(b, XMVectorScale(n, XMVectorGetX(XMVector3Dot(n, b))));

			float handedness = 1.0f;
			if (XMVectorGetX(XMVector3LengthSq(b)) >= 1.0e-8f)
			{
				b = XMVector3Normalize(b);
				const float det = XMVectorGetX(XMVector3Dot(XMVector3Cross(n, t), b));
				handedness = (det < 0.0f) ? -1.0f : 1.0f;
			}

			XMFLOAT3 out{};
			XMStoreFloat3(&out, t);
			vertices[i].tangent = XMFLOAT4(out.x, out.y, out.z, handedness);
		}
	}


	bool ReadColor(const tinygltf::Model& model, int accessorIndex,
		std::vector<XMFLOAT4>& out)
	{
		if (accessorIndex < 0) return false;
		if (accessorIndex >= (int)model.accessors.size()) return false;

		const auto& acc = model.accessors[accessorIndex];

		if (acc.type != TINYGLTF_TYPE_VEC3 &&
			acc.type != TINYGLTF_TYPE_VEC4)
		{
			return false;
		}

		out.resize(acc.count);
		for (size_t i = 0; i < acc.count; ++i)
		{
			const uint8_t* base = AccessorElemPtr(model, acc, i);
			if (!base) return false;

			XMFLOAT4 c(1, 1, 1, 1);

			switch (acc.componentType)
			{
			case TINYGLTF_COMPONENT_TYPE_FLOAT:
			{
				const float* pf = reinterpret_cast<const float*>(base);
				c.x = pf[0];
				c.y = pf[1];
				c.z = pf[2];
				c.w = (acc.type == TINYGLTF_TYPE_VEC4) ? pf[3] : 1.0f;
				break;
			}
			case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
			{
				const uint8_t* pc = reinterpret_cast<const uint8_t*>(base);
				c.x = pc[0] / 255.0f;
				c.y = pc[1] / 255.0f;
				c.z = pc[2] / 255.0f;
				c.w = (acc.type == TINYGLTF_TYPE_VEC4) ? (pc[3] / 255.0f) : 1.0f;
				break;
			}
			case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
			{
				const uint16_t* ps = reinterpret_cast<const uint16_t*>(base);
				c.x = ps[0] / 65535.0f;
				c.y = ps[1] / 65535.0f;
				c.z = ps[2] / 65535.0f;
				c.w = (acc.type == TINYGLTF_TYPE_VEC4) ? (ps[3] / 65535.0f) : 1.0f;
				break;
			}
			default:
				return false;
			}

			out[i] = c;
		}

		return true;
	}

	bool ReadIndices(const tinygltf::Model& model, int accessorIndex,
		std::vector<uint32_t>& out)
	{
		if (accessorIndex < 0) return false;
		if (accessorIndex >= (int)model.accessors.size()) return false;

		const auto& acc = model.accessors[accessorIndex];
		if (acc.type != TINYGLTF_TYPE_SCALAR) return false;
		if (acc.bufferView < 0) return false;
		if (acc.bufferView >= (int)model.bufferViews.size()) return false;

		const auto& bv = model.bufferViews[acc.bufferView];
		if (bv.buffer < 0 || bv.buffer >= (int)model.buffers.size()) return false;
		const auto& buf = model.buffers[bv.buffer];

		const uint8_t* base =
			buf.data.data() + bv.byteOffset + acc.byteOffset;

		out.resize(acc.count);

		switch (acc.componentType)
		{
		case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
		{
			const uint8_t* src =
				reinterpret_cast<const uint8_t*>(base);
			for (size_t i = 0; i < acc.count; ++i)
			{
				out[i] = src[i];
			}
			break;
		}
		case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
		{
			const uint16_t* src =
				reinterpret_cast<const uint16_t*>(base);
			for (size_t i = 0; i < acc.count; ++i)
			{
				out[i] = src[i];
			}
			break;
		}
		case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
		{
			const uint32_t* src =
				reinterpret_cast<const uint32_t*>(base);
			for (size_t i = 0; i < acc.count; ++i)
			{
				out[i] = src[i];
			}
			break;
		}
		default:
			return false;
		}

		return true;
	}
	// float の SCALAR accessor を読み込む。
	bool ReadScalarF(const tinygltf::Model& model, int accessorIndex,
		std::vector<float>& out)
	{
		if (accessorIndex < 0) return false;
		if (accessorIndex >= (int)model.accessors.size()) return false;

		const auto& acc = model.accessors[accessorIndex];
		if (acc.type != TINYGLTF_TYPE_SCALAR ||
			acc.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT)
		{
			return false;
		}

		out.resize(acc.count);
		for (size_t i = 0; i < acc.count; ++i)
		{
			const float* p =
				reinterpret_cast<const float*>(AccessorElemPtr(model, acc, i));
			if (!p) return false;
			out[i] = p[0];
		}
		return true;
	}
	// キーフレームの値を読む。CUBICSPLINE は inTangent, value, outTangent の順なので value だけ読む。
	template <class T, class Make>
	bool ReadKeyframeValues(const tinygltf::Model& model, const tinygltf::Accessor& outAcc, size_t keyCount,
		std::vector<T>& values, Make&& make)
	{
		values.resize(keyCount);
		size_t stride = 1;
		size_t offset = 0;
		if (outAcc.count == keyCount * 3)
		{
			stride = 3;
			offset = kCubicSplineValueOffset;
		}
		else if (outAcc.count != keyCount)
		{
			return false;
		}
		for (size_t k = 0; k < keyCount; ++k)
		{
			const float* p = reinterpret_cast<const float*>(AccessorElemPtr(model, outAcc, (int)(k * stride + offset)));
			if (!p) return false;
			values[k] = make(p);
		}
		return true;
	}

	// glTF の animations を ModelData::AnimationClip に変換する。
	void BuildAnimationsFromGltf(const tinygltf::Model& src,
		std::vector<ModelData::AnimationClip>& dst)
	{
		using DirectX::XMFLOAT3;
		using DirectX::XMFLOAT4;
		const auto makeVec3 = [](const float* p) { return XMFLOAT3(p[0], p[1], p[2]); };
		const auto makeVec4 = [](const float* p) { return XMFLOAT4(p[0], p[1], p[2], p[3]); };

		dst.clear();
		dst.reserve(src.animations.size());
		for (size_t ai = 0; ai < src.animations.size(); ++ai)
		{
			const auto& anim = src.animations[ai];
			ModelData::AnimationClip clip;
			clip.name = anim.name.empty() ? ("Anim" + std::to_string(ai)) : anim.name;
			clip.duration = 0.0f;

			for (const auto& channel : anim.channels)
			{
				if (channel.sampler < 0 || channel.sampler >= (int)anim.samplers.size()) continue;
				const auto& sampler = anim.samplers[channel.sampler];
				const int nodeIndex = channel.target_node;
				if (nodeIndex < 0 || nodeIndex >= (int)src.nodes.size()) continue;

				std::vector<float> times;
				if (!ReadScalarF(src, sampler.input, times) || times.empty()) continue;
				clip.duration = (std::max)(clip.duration, times.back());

				auto& track = clip.tracks[nodeIndex];
				if (sampler.output < 0 || sampler.output >= (int)src.accessors.size()) continue;
				const auto& outAcc = src.accessors[sampler.output];
				const size_t keyCount = times.size();

				const std::string& path = channel.target_path;
				if (path == "translation")
				{
					track.timesT = times;
					ReadKeyframeValues(src, outAcc, keyCount, track.valuesT, makeVec3);
				}
				else if (path == "scale")
				{
					track.timesS = times;
					ReadKeyframeValues(src, outAcc, keyCount, track.valuesS, makeVec3);
				}
				else if (path == "rotation")
				{
					track.timesR = times;
					// 回転クォータニオンは正規化しておく。
					if (ReadKeyframeValues(src, outAcc, keyCount, track.valuesR, makeVec4))
					{
						for (auto& q : track.valuesR) DirectX::XMStoreFloat4(&q, DirectX::XMVector4Normalize(DirectX::XMLoadFloat4(&q)));
					}
				}
			}

			if (!clip.tracks.empty()) dst.push_back(std::move(clip));
		}
	}


	std::string NormalizeRetargetNodeName(std::string name)
	{
		// DCCのnamespaceやRig prefixが付いていても同じボーンとして照合する。
		const size_t separator = name.find_last_of(":|/\\");
		if (separator != std::string::npos && separator + 1 < name.size())
		{
			name = name.substr(separator + 1);
		}

		std::string key;
		key.reserve(name.size());
		for (unsigned char c : name)
		{
			if (std::isalnum(c)) key.push_back(static_cast<char>(std::tolower(c)));
		}

		const std::string mixamoPrefix = "mixamorig";
		if (key.rfind(mixamoPrefix, 0) == 0) key.erase(0, mixamoPrefix.size());
		return key;
	}

	std::string SimplifyRetargetClipName(std::string name)
	{
		const size_t separator = name.find_last_of('|');
		if (separator != std::string::npos && separator + 1 < name.size())
		{
			name = name.substr(separator + 1);
		}

		auto trim = [](std::string& value)
		{
			while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
			while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
		};
		trim(name);

		const std::string suffix = " Retarget";
		if (name.size() >= suffix.size() &&
			name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
		{
			name.erase(name.size() - suffix.size());
			trim(name);
		}
		return name;
	}

	struct AnimationDocumentFileStamp
	{
		std::filesystem::path path;
		std::uintmax_t size = 0;
		std::filesystem::file_time_type writeTime{};
	};

	struct CachedAnimationDocument
	{
		std::shared_ptr<const tinygltf::Model> model;
		std::vector<AnimationDocumentFileStamp> dependencies;
		std::string warning;
	};

	std::mutex& AnimationDocumentCacheMutex()
	{
		static std::mutex mutex;
		return mutex;
	}

	std::unordered_map<std::string, CachedAnimationDocument>& AnimationDocumentCache()
	{
		// Animation source glTFs can be several MB. Keep their parsed tinygltf documents for the
		// process lifetime so multiple Player/Enemy renderers do not parse the same source again.
		static auto* cache = new std::unordered_map<std::string, CachedAnimationDocument>();
		return *cache;
	}

	bool TryGetAnimationFileStamp(const std::filesystem::path& path, AnimationDocumentFileStamp& out)
	{
		std::error_code ec;
		if (path.empty() || !std::filesystem::exists(path, ec) || ec) return false;
		ec.clear();
		const auto size = std::filesystem::file_size(path, ec);
		if (ec) return false;
		ec.clear();
		const auto writeTime = std::filesystem::last_write_time(path, ec);
		if (ec) return false;
		out.path = path;
		out.size = size;
		out.writeTime = writeTime;
		return true;
	}

	bool AnimationDocumentStampsStillValid(const std::vector<AnimationDocumentFileStamp>& dependencies)
	{
		if (dependencies.empty()) return false;
		for (const auto& dep : dependencies)
		{
			AnimationDocumentFileStamp current{};
			if (!TryGetAnimationFileStamp(dep.path, current) ||
				current.size != dep.size || current.writeTime != dep.writeTime)
			{
				return false;
			}
		}
		return true;
	}

	std::string MakeAnimationDocumentCacheKey(const std::string& pathUtf8, std::filesystem::path& outSourcePath)
	{
		outSourcePath = Win32PathUtils::Utf8ToFsPath(pathUtf8);
		std::error_code ec;
		std::filesystem::path absolute = std::filesystem::absolute(outSourcePath, ec);
		if (!ec) outSourcePath = absolute;
		outSourcePath = outSourcePath.lexically_normal();
		std::string key = Win32PathUtils::FsPathToUtf8Generic(outSourcePath);
#if defined(_WIN32)
		for (char& ch : key)
		{
			const unsigned char c = static_cast<unsigned char>(ch);
			if (c >= 'A' && c <= 'Z') ch = static_cast<char>(c - 'A' + 'a');
		}
#endif
		return key;
	}

	std::vector<AnimationDocumentFileStamp> BuildAnimationDocumentDependencyStamps(
		const std::filesystem::path& sourcePath,
		const tinygltf::Model& model)
	{
		std::vector<AnimationDocumentFileStamp> dependencies;
		AnimationDocumentFileStamp sourceStamp{};
		if (!TryGetAnimationFileStamp(sourcePath, sourceStamp)) return dependencies;
		dependencies.push_back(sourceStamp);

		const std::filesystem::path sourceDir = sourcePath.parent_path();
		for (const auto& buffer : model.buffers)
		{
			if (buffer.uri.empty() || buffer.uri.rfind("data:", 0) == 0) continue;
			std::filesystem::path dependency = Win32PathUtils::Utf8ToFsPath(buffer.uri);
			if (dependency.is_relative()) dependency = sourceDir / dependency;
			dependency = dependency.lexically_normal();
			AnimationDocumentFileStamp stamp{};
			if (TryGetAnimationFileStamp(dependency, stamp)) dependencies.push_back(std::move(stamp));
		}
		return dependencies;
	}

	std::shared_ptr<const tinygltf::Model> LoadGltfAnimationDocumentCached(
		const std::string& pathUtf8,
		std::string& error,
		std::string& warning)
	{
		error.clear();
		warning.clear();

		std::filesystem::path sourcePath;
		const std::string cacheKey = MakeAnimationDocumentCacheKey(pathUtf8, sourcePath);
		if (!cacheKey.empty())
		{
			std::scoped_lock lock(AnimationDocumentCacheMutex());
			auto found = AnimationDocumentCache().find(cacheKey);
			if (found != AnimationDocumentCache().end() &&
				found->second.model &&
				AnimationDocumentStampsStillValid(found->second.dependencies))
			{
				warning = found->second.warning;
				return found->second.model;
			}
		}

		auto parsed = std::make_shared<tinygltf::Model>();
		tinygltf::TinyGLTF loader;
		std::string lower = pathUtf8;
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		const bool ok = (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".glb")
			? loader.LoadBinaryFromFile(parsed.get(), &error, &warning, pathUtf8)
			: loader.LoadASCIIFromFile(parsed.get(), &error, &warning, pathUtf8);
		if (!ok) return {};

		std::vector<AnimationDocumentFileStamp> dependencies =
			BuildAnimationDocumentDependencyStamps(sourcePath, *parsed);
		if (!cacheKey.empty() && !dependencies.empty())
		{
			std::scoped_lock lock(AnimationDocumentCacheMutex());
			CachedAnimationDocument entry{};
			entry.model = parsed;
			entry.dependencies = std::move(dependencies);
			entry.warning = warning;
			AnimationDocumentCache()[cacheKey] = std::move(entry);
		}
		return parsed;
	}


	struct PersistentAnimationImportSource
	{
		std::vector<std::string> nodeNames;
		std::vector<XMFLOAT3> nodeTranslations;
		std::vector<std::uint8_t> rootFlags;
		std::vector<ModelData::AnimationClip> clips;
	};

	constexpr std::uint32_t kAnimationImportCacheMagic = 0x344D4E41u; // "ANM4"
	constexpr std::uint32_t kAnimationImportCacheVersion = 1u;
	constexpr std::uint32_t kAnimationImportCacheMaxItems = 2000000u;

	std::uint64_t AnimationCacheHashAppend(std::uint64_t h, const void* data, std::size_t bytes)
	{
		const auto* p = static_cast<const std::uint8_t*>(data);
		for (std::size_t i = 0; i < bytes; ++i)
		{
			h ^= static_cast<std::uint64_t>(p[i]);
			h *= 1099511628211ull;
		}
		return h;
	}

	void AppendAnimationFileStampHash(std::uint64_t& h, const std::filesystem::path& path)
	{
		std::error_code ec;
		const std::filesystem::path normalized = std::filesystem::absolute(path, ec).lexically_normal();
		const std::filesystem::path effective = ec ? path.lexically_normal() : normalized;
		const std::string key = Win32PathUtils::FsPathToUtf8Generic(effective);
		h = AnimationCacheHashAppend(h, key.data(), key.size());
		ec.clear();
		const auto size = std::filesystem::file_size(effective, ec);
		const std::uint64_t size64 = ec ? 0ull : static_cast<std::uint64_t>(size);
		h = AnimationCacheHashAppend(h, &size64, sizeof(size64));
		ec.clear();
		const auto wt = std::filesystem::last_write_time(effective, ec);
		const std::int64_t ticks = ec ? 0ll : static_cast<std::int64_t>(wt.time_since_epoch().count());
		h = AnimationCacheHashAppend(h, &ticks, sizeof(ticks));
	}

	std::vector<std::filesystem::path> BuildModelBinaryDependencies(const std::string& pathUtf8)
	{
		const std::filesystem::path source = Win32PathUtils::Utf8ToFsPath(pathUtf8);
		if (source.extension() != L".gltf") return {};

		// v8: after the first import the exact dependency list lives in <model>.meta.
		// Reuse it so a fresh Visual Studio process does not enumerate the whole folder again.
		auto recorded = AssetMeta::GetRecordedDependencies(source);
		std::vector<std::filesystem::path> bins;
		for (const auto& dep : recorded)
		{
			std::wstring ext = dep.extension().wstring();
			std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
			if (ext == L".bin") bins.push_back(dep);
		}
		if (!bins.empty())
		{
			std::sort(bins.begin(), bins.end());
			return bins;
		}

		std::error_code ec;
		if (std::filesystem::exists(source.parent_path(), ec) && !ec)
		{
			for (std::filesystem::directory_iterator it(source.parent_path(), ec), last; !ec && it != last; it.increment(ec))
			{
				std::error_code itemEc;
				if (!it->is_regular_file(itemEc) || itemEc) continue;
				std::wstring ext = it->path().extension().wstring();
				std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
				if (ext == L".bin") bins.push_back(it->path());
			}
		}
		std::sort(bins.begin(), bins.end());
		return bins;
	}

	std::uint64_t BuildAnimationImportPersistentKey(const std::string& pathUtf8)
	{
		std::filesystem::path source = Win32PathUtils::Utf8ToFsPath(pathUtf8);
		std::uint64_t h = 1469598103934665603ull;
		AppendAnimationFileStampHash(h, source);
		for (const auto& bin : BuildModelBinaryDependencies(pathUtf8)) AppendAnimationFileStampHash(h, bin);
		return h;
	}

	std::filesystem::path LegacyAnimationImportPersistentCachePath(std::uint64_t key)
	{
		char name[40]{};
		std::snprintf(name, sizeof(name), "%016llx.animcache", static_cast<unsigned long long>(key));
		return std::filesystem::path("AssetCache") / "AnimationImportCache" / name;
	}

	AssetMeta::CacheLookup ResolveAnimationImportMetaCache(const std::string& pathUtf8)
	{
		const std::filesystem::path source = Win32PathUtils::Utf8ToFsPath(pathUtf8);
		const auto deps = BuildModelBinaryDependencies(pathUtf8);
		return AssetMeta::ResolveCache(source, AssetMeta::AssetType::Model, "animation-import",
			kAnimationImportCacheVersion, std::filesystem::path("AssetCache") / "AnimationImportCache",
			".animcache", {}, deps, {});
	}

	template<class T>
	bool ReadAnimationPod(std::ifstream& in, T& value)
	{
		in.read(reinterpret_cast<char*>(&value), sizeof(T));
		return static_cast<bool>(in);
	}

	template<class T>
	void WriteAnimationPod(std::ofstream& out, const T& value)
	{
		out.write(reinterpret_cast<const char*>(&value), sizeof(T));
	}

	bool ReadAnimationString(std::ifstream& in, std::string& text)
	{
		std::uint32_t bytes = 0;
		if (!ReadAnimationPod(in, bytes) || bytes > 16u * 1024u * 1024u) return false;
		text.resize(bytes);
		if (bytes != 0) in.read(text.data(), static_cast<std::streamsize>(bytes));
		return static_cast<bool>(in);
	}

	void WriteAnimationString(std::ofstream& out, const std::string& text)
	{
		const std::uint32_t bytes = static_cast<std::uint32_t>((std::min)(text.size(), static_cast<std::size_t>(0xffffffffu)));
		WriteAnimationPod(out, bytes);
		if (bytes != 0) out.write(text.data(), static_cast<std::streamsize>(bytes));
	}

	template<class T>
	bool ReadAnimationVector(std::ifstream& in, std::vector<T>& values)
	{
		std::uint32_t count = 0;
		if (!ReadAnimationPod(in, count) || count > kAnimationImportCacheMaxItems) return false;
		values.resize(count);
		if (count != 0) in.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(sizeof(T) * values.size()));
		return static_cast<bool>(in);
	}

	template<class T>
	void WriteAnimationVector(std::ofstream& out, const std::vector<T>& values)
	{
		const std::uint32_t count = static_cast<std::uint32_t>((std::min)(values.size(), static_cast<std::size_t>(kAnimationImportCacheMaxItems)));
		WriteAnimationPod(out, count);
		if (count != 0) out.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(sizeof(T) * count));
	}

	bool ReadAnimationImportPersistentFile(const std::filesystem::path& path, PersistentAnimationImportSource& data)
	{
		data = {};
		std::ifstream in(path, std::ios::binary);
		if (!in) return false;

		std::uint32_t magic = 0, version = 0, nodeCount = 0, clipCount = 0;
		if (!ReadAnimationPod(in, magic) || !ReadAnimationPod(in, version) ||
			!ReadAnimationPod(in, nodeCount) || !ReadAnimationPod(in, clipCount) ||
			magic != kAnimationImportCacheMagic || version != kAnimationImportCacheVersion ||
			nodeCount > kAnimationImportCacheMaxItems || clipCount > 100000u)
		{
			return false;
		}

		data.nodeNames.resize(nodeCount);
		data.nodeTranslations.resize(nodeCount);
		data.rootFlags.resize(nodeCount);
		for (std::uint32_t i = 0; i < nodeCount; ++i)
		{
			if (!ReadAnimationString(in, data.nodeNames[i]) ||
				!ReadAnimationPod(in, data.nodeTranslations[i]) || !ReadAnimationPod(in, data.rootFlags[i])) return false;
		}

		data.clips.resize(clipCount);
		for (auto& clip : data.clips)
		{
			std::uint32_t trackCount = 0;
			if (!ReadAnimationString(in, clip.name) || !ReadAnimationPod(in, clip.duration) ||
				!ReadAnimationPod(in, trackCount) || trackCount > kAnimationImportCacheMaxItems) return false;
			for (std::uint32_t ti = 0; ti < trackCount; ++ti)
			{
				std::int32_t nodeIndex = -1;
				ModelData::AnimTrack track{};
				if (!ReadAnimationPod(in, nodeIndex) ||
					!ReadAnimationVector(in, track.timesT) || !ReadAnimationVector(in, track.valuesT) ||
					!ReadAnimationVector(in, track.timesR) || !ReadAnimationVector(in, track.valuesR) ||
					!ReadAnimationVector(in, track.timesS) || !ReadAnimationVector(in, track.valuesS)) return false;
				clip.tracks.emplace(static_cast<int>(nodeIndex), std::move(track));
			}
		}
		return static_cast<bool>(in);
	}

	bool WriteAnimationImportPersistentFile(const std::filesystem::path& path, const PersistentAnimationImportSource& data)
	{
		if (data.nodeNames.size() != data.nodeTranslations.size() || data.nodeNames.size() != data.rootFlags.size()) return false;
		if (data.nodeNames.size() > kAnimationImportCacheMaxItems || data.clips.size() > 100000u) return false;
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return false;
		auto temp = path;
		temp += ".tmp";
		std::ofstream out(temp, std::ios::binary | std::ios::trunc);
		if (!out) return false;

		WriteAnimationPod(out, kAnimationImportCacheMagic);
		WriteAnimationPod(out, kAnimationImportCacheVersion);
		const std::uint32_t nodeCount = static_cast<std::uint32_t>(data.nodeNames.size());
		const std::uint32_t clipCount = static_cast<std::uint32_t>(data.clips.size());
		WriteAnimationPod(out, nodeCount);
		WriteAnimationPod(out, clipCount);
		for (std::uint32_t i = 0; i < nodeCount; ++i)
		{
			WriteAnimationString(out, data.nodeNames[i]);
			WriteAnimationPod(out, data.nodeTranslations[i]);
			WriteAnimationPod(out, data.rootFlags[i]);
		}
		for (const auto& clip : data.clips)
		{
			WriteAnimationString(out, clip.name);
			WriteAnimationPod(out, clip.duration);
			const std::uint32_t trackCount = static_cast<std::uint32_t>((std::min)(clip.tracks.size(), static_cast<std::size_t>(kAnimationImportCacheMaxItems)));
			WriteAnimationPod(out, trackCount);
			std::uint32_t written = 0;
			for (const auto& [nodeIndex, track] : clip.tracks)
			{
				if (written++ >= trackCount) break;
				const std::int32_t index = static_cast<std::int32_t>(nodeIndex);
				WriteAnimationPod(out, index);
				WriteAnimationVector(out, track.timesT); WriteAnimationVector(out, track.valuesT);
				WriteAnimationVector(out, track.timesR); WriteAnimationVector(out, track.valuesR);
				WriteAnimationVector(out, track.timesS); WriteAnimationVector(out, track.valuesS);
			}
		}
		out.flush();
		if (!out.good()) { out.close(); std::filesystem::remove(temp, ec); return false; }
		out.close();
		std::filesystem::remove(path, ec); ec.clear();
		std::filesystem::rename(temp, path, ec);
		if (ec) { std::filesystem::remove(temp, ec); return false; }
		return true;
	}

	bool TryLoadAnimationImportPersistentCache(const std::string& pathUtf8, PersistentAnimationImportSource& data)
	{
		const auto lookup = ResolveAnimationImportMetaCache(pathUtf8);
		if (lookup.valid && ReadAnimationImportPersistentFile(lookup.cachePath, data)) return true;

		// v7以前のhash名cacheを一度だけ移行する。巨大glTFの再解析は不要。
		const auto legacyPath = LegacyAnimationImportPersistentCachePath(BuildAnimationImportPersistentKey(pathUtf8));
		if (!ReadAnimationImportPersistentFile(legacyPath, data)) return false;
		if (WriteAnimationImportPersistentFile(lookup.cachePath, data))
		{
			const auto deps = BuildModelBinaryDependencies(pathUtf8);
			auto logicalDeps = AssetMeta::GetRecordedDependencies(Win32PathUtils::Utf8ToFsPath(pathUtf8));
			if (logicalDeps.empty()) logicalDeps = deps;
			AssetMeta::CommitCache(Win32PathUtils::Utf8ToFsPath(pathUtf8), AssetMeta::AssetType::Model,
				"animation-import", kAnimationImportCacheVersion, lookup.cachePath, deps, logicalDeps);
		}
		return true;
	}

	void StoreAnimationImportPersistentCache(const std::string& pathUtf8, const PersistentAnimationImportSource& data)
	{
		const auto lookup = ResolveAnimationImportMetaCache(pathUtf8);
		if (!WriteAnimationImportPersistentFile(lookup.cachePath, data)) return;
		const auto deps = BuildModelBinaryDependencies(pathUtf8);
		auto logicalDeps = AssetMeta::GetRecordedDependencies(Win32PathUtils::Utf8ToFsPath(pathUtf8));
		if (logicalDeps.empty()) logicalDeps = deps;
		AssetMeta::CommitCache(Win32PathUtils::Utf8ToFsPath(pathUtf8), AssetMeta::AssetType::Model,
			"animation-import", kAnimationImportCacheVersion, lookup.cachePath, deps, logicalDeps);
	}

	PersistentAnimationImportSource BuildPersistentAnimationImportSource(const tinygltf::Model& source)
	{
		PersistentAnimationImportSource data{};
		const std::size_t nodeCount = source.nodes.size();
		data.nodeNames.resize(nodeCount);
		data.nodeTranslations.resize(nodeCount, XMFLOAT3(0.0f, 0.0f, 0.0f));
		data.rootFlags.resize(nodeCount, 0u);
		std::vector<int> parents(nodeCount, -1);
		for (std::size_t i = 0; i < nodeCount; ++i)
		{
			for (const int child : source.nodes[i].children)
			{
				if (child >= 0 && child < static_cast<int>(nodeCount)) parents[static_cast<std::size_t>(child)] = static_cast<int>(i);
			}
		}
		for (std::size_t i = 0; i < nodeCount; ++i)
		{
			const auto& node = source.nodes[i];
			data.nodeNames[i] = node.name;
			if (node.translation.size() >= 3)
			{
				data.nodeTranslations[i] = { static_cast<float>(node.translation[0]), static_cast<float>(node.translation[1]), static_cast<float>(node.translation[2]) };
			}
			else if (node.matrix.size() >= 16)
			{
				data.nodeTranslations[i] = { static_cast<float>(node.matrix[12]), static_cast<float>(node.matrix[13]), static_cast<float>(node.matrix[14]) };
			}
			const std::string normalized = NormalizeRetargetNodeName(node.name);
			data.rootFlags[i] = (normalized == "root" || normalized == "rootmotion" || normalized == "master" || parents[i] < 0) ? 1u : 0u;
		}
		BuildAnimationsFromGltf(source, data.clips);
		return data;
	}

	// -----------------------------------------------------------------------------
	// Persistent CPU model cache (cold-start optimization)
	// -----------------------------------------------------------------------------
	// Scene .scene.bin avoids JSON parsing, but a fresh process still paid tinygltf +
	// accessor conversion + tangent generation for every unique model.  This cache
	// persists only CPU-owned POD/string data.  No D3D12 pointers/resources are ever
	// serialized, so it is safe across Visual Studio process restarts and GPU drivers.
	struct ModelCpuMaterialRecord
	{
		XMFLOAT4 baseColor{ 1, 1, 1, 1 };
		XMFLOAT3 emissive{ 0, 0, 0 };
		float metallic = 0.0f;
		float roughness = 1.0f;
		float ior = 1.5f;
		float specular = 1.0f;
		float ao = 1.0f;
		float clearcoat = 0.0f;
		float transmission = 0.0f;
		// 視差（深度テクスチャ）の設定。glTF の extras.parallax から読む。
		std::uint32_t parallaxEnabled = 0;
		float parallaxHeightScale = 0.015f;
		float parallaxMinLayers = 8.0f;
		float parallaxMaxLayers = 24.0f;
		float parallaxMaxOffset = 0.01f;
	};

	struct ModelCpuNodeRecord
	{
		std::string name;
		XMFLOAT3 position{ 0,0,0 };
		XMFLOAT3 rotation{ 0,0,0 };
		XMFLOAT3 scale{ 1,1,1 };
		XMFLOAT4X4 world{};
		std::int32_t parent = -1;
		std::vector<std::int32_t> children;
		std::int32_t meshPartStart = -1;
		std::int32_t meshPartCount = 0;
		std::int32_t skinIndex = -1;
	};

	struct ModelCpuPartRecord
	{
		std::int32_t nodeIndex = -1;
		std::int32_t skinIndex = -1;
		std::uint8_t skinned = 0;
		std::string meshletKey;
		ModelCpuMaterialRecord material{};
		std::string baseTexture;
		std::string normalTexture;
		std::string heightTexture;
		std::string metallicRoughnessTexture;
		std::string occlusionTexture;
		std::string emissiveTexture;
		std::shared_ptr<std::vector<SimpleVertex>> vertices = std::make_shared<std::vector<SimpleVertex>>();
		std::shared_ptr<std::vector<std::uint32_t>> indices = std::make_shared<std::vector<std::uint32_t>>();
	};

	struct ModelCpuCacheData
	{
		std::vector<ModelCpuNodeRecord> nodes;
		std::vector<ModelData::Skin> skins;
		std::vector<ModelCpuPartRecord> parts;
		XMFLOAT3 boundsCenter{ 0,0,0 };
		// AABBの半サイズ。境界球だけでは細長いモデルの形が分からないので、
		// キャッシュからの復元でも必ず一緒に持ち帰る。
		XMFLOAT3 boundsExtents{ 0,0,0 };
		float boundsRadius = 0.0f;
		std::uint8_t hasBounds = 0;
		std::uint8_t hasSkinned = 0;
	};

	constexpr std::uint32_t kModelCpuCacheMagic = 0x374C444Du; // "MDL7"
	constexpr std::uint32_t kModelCpuCacheVersion = 4u;   // 4: 視差（深度テクスチャ）の設定を追加
	constexpr std::uint32_t kModelCpuCacheMaxNodes = 1000000u;
	constexpr std::uint32_t kModelCpuCacheMaxParts = 1000000u;
	constexpr std::uint32_t kModelCpuCacheMaxJoints = 4000000u;
	constexpr std::uint32_t kModelCpuCacheMaxVertices = 12000000u;
	constexpr std::uint32_t kModelCpuCacheMaxIndices = 36000000u;
	static_assert(std::is_trivially_copyable_v<SimpleVertex>, "Model CPU cache requires POD-like SimpleVertex");
	static_assert(std::is_trivially_copyable_v<ModelCpuMaterialRecord>, "Model CPU cache requires POD-like material record");

	std::string NormalizeModelCpuCacheSourceKey(const std::string& pathUtf8)
	{
		std::error_code ec;
		std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(pathUtf8);
		std::filesystem::path abs = std::filesystem::absolute(p, ec);
		if (!ec) p = abs;
		p = p.lexically_normal();
		std::string key = Win32PathUtils::FsPathToUtf8Generic(p);
#if defined(_WIN32)
		for (char& c : key)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
		}
#endif
		return key;
	}

	std::vector<std::filesystem::path> BuildModelLogicalDependencies(
		const std::string& pathUtf8,
		const ModelCpuCacheData& data)
	{
		std::vector<std::filesystem::path> deps = BuildModelBinaryDependencies(pathUtf8);
		std::unordered_set<std::string> seen;
		for (const auto& dep : deps) seen.insert(NormalizeModelCpuCacheSourceKey(Win32PathUtils::FsPathToUtf8Generic(dep)));
		auto addTexture = [&](const std::string& utf8)
		{
			if (utf8.empty()) return;
			const auto path = Win32PathUtils::Utf8ToFsPath(utf8);
			const std::string key = NormalizeModelCpuCacheSourceKey(Win32PathUtils::FsPathToUtf8Generic(path));
			if (seen.emplace(key).second) deps.push_back(path);
		};
		for (const auto& part : data.parts)
		{
			addTexture(part.baseTexture);
			addTexture(part.normalTexture);
			addTexture(part.heightTexture);
			addTexture(part.metallicRoughnessTexture);
			addTexture(part.occlusionTexture);
			addTexture(part.emissiveTexture);
		}
		return deps;
	}

	std::uint64_t ModelCpuSourceStamp(const std::string& pathUtf8)
	{
		return BuildAnimationImportPersistentKey(pathUtf8);
	}

	std::filesystem::path LegacyModelCpuPersistentCachePath(const std::string& pathUtf8)
	{
		const std::uint64_t sourceStamp = ModelCpuSourceStamp(pathUtf8);
		const std::string normalized = NormalizeModelCpuCacheSourceKey(pathUtf8);
		std::uint64_t pathHash = 1469598103934665603ull;
		pathHash = AnimationCacheHashAppend(pathHash, normalized.data(), normalized.size());
		char name[64]{};
		std::snprintf(name, sizeof(name), "%016llx_%016llx.modelcpu",
			static_cast<unsigned long long>(pathHash),
			static_cast<unsigned long long>(sourceStamp));
		return std::filesystem::path("AssetCache") / "ModelCpuCache" / name;
	}

	AssetMeta::CacheLookup ResolveModelCpuMetaCache(const std::string& pathUtf8)
	{
		const std::filesystem::path source = Win32PathUtils::Utf8ToFsPath(pathUtf8);
		const auto deps = BuildModelBinaryDependencies(pathUtf8);
		return AssetMeta::ResolveCache(source, AssetMeta::AssetType::Model, "model-cpu",
			kModelCpuCacheVersion, std::filesystem::path("AssetCache") / "ModelCpuCache",
			".modelcpu", {}, deps, {});
	}

	std::string ModelCpuMemoryKey(const AssetMeta::CacheLookup& lookup)
	{
		char suffix[32]{};
		std::snprintf(suffix, sizeof(suffix), "#%016llx", static_cast<unsigned long long>(lookup.validationToken));
		return lookup.guid + suffix;
	}

	template<class T>
	bool ReadModelVector(std::ifstream& in, std::vector<T>& values, std::uint32_t maxCount)
	{
		std::uint32_t count = 0;
		if (!ReadAnimationPod(in, count) || count > maxCount) return false;
		values.resize(count);
		if (count != 0)
		{
			const std::uint64_t bytes = static_cast<std::uint64_t>(sizeof(T)) * count;
			if (bytes > static_cast<std::uint64_t>((std::numeric_limits<std::streamsize>::max)())) return false;
			in.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(bytes));
		}
		return static_cast<bool>(in);
	}

	template<class T>
	void WriteModelVector(std::ofstream& out, const std::vector<T>& values)
	{
		const std::uint32_t count = static_cast<std::uint32_t>((std::min)(values.size(), static_cast<std::size_t>(0xffffffffu)));
		WriteAnimationPod(out, count);
		if (count != 0)
		{
			out.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(sizeof(T) * count));
		}
	}

	bool ReadModelCpuPersistentFile(const std::filesystem::path& path, ModelCpuCacheData& data)
	{
		data = {};
		std::ifstream in(path, std::ios::binary);
		if (!in) return false;
		std::uint32_t magic = 0, version = 0, vertexSize = 0, materialSize = 0, nodeCount = 0, skinCount = 0, partCount = 0;
		if (!ReadAnimationPod(in, magic) || !ReadAnimationPod(in, version) || !ReadAnimationPod(in, vertexSize) ||
			!ReadAnimationPod(in, materialSize) || !ReadAnimationPod(in, nodeCount) || !ReadAnimationPod(in, skinCount) || !ReadAnimationPod(in, partCount) ||
			magic != kModelCpuCacheMagic || version != kModelCpuCacheVersion || vertexSize != static_cast<std::uint32_t>(sizeof(SimpleVertex)) ||
			materialSize != static_cast<std::uint32_t>(sizeof(ModelCpuMaterialRecord)) ||
			nodeCount > kModelCpuCacheMaxNodes || skinCount > kModelCpuCacheMaxNodes || partCount > kModelCpuCacheMaxParts)
		{
			return false;
		}

		if (!ReadAnimationPod(in, data.boundsCenter) || !ReadAnimationPod(in, data.boundsExtents) ||
			!ReadAnimationPod(in, data.boundsRadius) ||
			!ReadAnimationPod(in, data.hasBounds) || !ReadAnimationPod(in, data.hasSkinned)) return false;

		data.nodes.resize(nodeCount);
		for (auto& n : data.nodes)
		{
			if (!ReadAnimationString(in, n.name) || !ReadAnimationPod(in, n.position) || !ReadAnimationPod(in, n.rotation) ||
				!ReadAnimationPod(in, n.scale) || !ReadAnimationPod(in, n.world) || !ReadAnimationPod(in, n.parent) ||
				!ReadModelVector(in, n.children, kModelCpuCacheMaxNodes) || !ReadAnimationPod(in, n.meshPartStart) ||
				!ReadAnimationPod(in, n.meshPartCount) || !ReadAnimationPod(in, n.skinIndex)) return false;
		}

		data.skins.resize(skinCount);
		std::uint64_t totalJoints = 0;
		for (auto& s : data.skins)
		{
			std::int32_t root = -1;
			std::uint64_t offset = 0;
			std::uint32_t jointCount = 0;
			if (!ReadAnimationPod(in, root) || !ReadAnimationPod(in, offset) || !ReadAnimationPod(in, jointCount)) return false;
			totalJoints += jointCount;
			if (totalJoints > kModelCpuCacheMaxJoints) return false;
			s.skeletonRoot = root;
			s.jointOffset = static_cast<std::size_t>(offset);
			s.joints.resize(jointCount);
			for (auto& j : s.joints)
			{
				std::int32_t nodeIndex = -1;
				if (!ReadAnimationPod(in, nodeIndex) || !ReadAnimationPod(in, j.inverseBind)) return false;
				j.nodeIndex = nodeIndex;
			}
		}

		data.parts.resize(partCount);
		std::uint64_t totalVertices = 0, totalIndices = 0;
		for (auto& p : data.parts)
		{
			if (!ReadAnimationPod(in, p.nodeIndex) || !ReadAnimationPod(in, p.skinIndex) || !ReadAnimationPod(in, p.skinned) ||
				!ReadAnimationString(in, p.meshletKey) || !ReadAnimationPod(in, p.material) ||
				!ReadAnimationString(in, p.baseTexture) || !ReadAnimationString(in, p.normalTexture) ||
				!ReadAnimationString(in, p.heightTexture) || !ReadAnimationString(in, p.metallicRoughnessTexture) ||
				!ReadAnimationString(in, p.occlusionTexture) || !ReadAnimationString(in, p.emissiveTexture) ||
				!ReadModelVector(in, *p.vertices, kModelCpuCacheMaxVertices) || !ReadModelVector(in, *p.indices, kModelCpuCacheMaxIndices)) return false;
			totalVertices += p.vertices->size();
			totalIndices += p.indices->size();
			if (totalVertices > kModelCpuCacheMaxVertices || totalIndices > kModelCpuCacheMaxIndices) return false;
		}
		return static_cast<bool>(in);
	}

	void StoreModelCpuPersistentFile(const std::string& pathUtf8, const ModelCpuCacheData& data)
	{
		if (data.nodes.size() > kModelCpuCacheMaxNodes || data.skins.size() > kModelCpuCacheMaxNodes || data.parts.size() > kModelCpuCacheMaxParts) return;
		std::uint64_t vertices = 0, indices = 0, joints = 0;
		for (const auto& p : data.parts)
		{
			if (!p.vertices || !p.indices) return;
			vertices += p.vertices->size();
			indices += p.indices->size();
		}
		for (const auto& s : data.skins) joints += s.joints.size();
		if (vertices > kModelCpuCacheMaxVertices || indices > kModelCpuCacheMaxIndices || joints > kModelCpuCacheMaxJoints) return;

		const auto lookup = ResolveModelCpuMetaCache(pathUtf8);
		const auto path = lookup.cachePath;
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		auto temp = path; temp += ".tmp";
		std::ofstream out(temp, std::ios::binary | std::ios::trunc);
		if (!out) return;
		WriteAnimationPod(out, kModelCpuCacheMagic);
		WriteAnimationPod(out, kModelCpuCacheVersion);
		const std::uint32_t vertexSize = static_cast<std::uint32_t>(sizeof(SimpleVertex));
		const std::uint32_t materialSize = static_cast<std::uint32_t>(sizeof(ModelCpuMaterialRecord));
		const std::uint32_t nodeCount = static_cast<std::uint32_t>(data.nodes.size());
		const std::uint32_t skinCount = static_cast<std::uint32_t>(data.skins.size());
		const std::uint32_t partCount = static_cast<std::uint32_t>(data.parts.size());
		WriteAnimationPod(out, vertexSize); WriteAnimationPod(out, materialSize); WriteAnimationPod(out, nodeCount); WriteAnimationPod(out, skinCount); WriteAnimationPod(out, partCount);
		WriteAnimationPod(out, data.boundsCenter); WriteAnimationPod(out, data.boundsExtents); WriteAnimationPod(out, data.boundsRadius); WriteAnimationPod(out, data.hasBounds); WriteAnimationPod(out, data.hasSkinned);
		for (const auto& n : data.nodes)
		{
			WriteAnimationString(out, n.name); WriteAnimationPod(out, n.position); WriteAnimationPod(out, n.rotation); WriteAnimationPod(out, n.scale);
			WriteAnimationPod(out, n.world); WriteAnimationPod(out, n.parent); WriteModelVector(out, n.children);
			WriteAnimationPod(out, n.meshPartStart); WriteAnimationPod(out, n.meshPartCount); WriteAnimationPod(out, n.skinIndex);
		}
		for (const auto& s : data.skins)
		{
			const std::int32_t root = static_cast<std::int32_t>(s.skeletonRoot);
			const std::uint64_t offset = static_cast<std::uint64_t>(s.jointOffset);
			const std::uint32_t count = static_cast<std::uint32_t>(s.joints.size());
			WriteAnimationPod(out, root); WriteAnimationPod(out, offset); WriteAnimationPod(out, count);
			for (const auto& j : s.joints)
			{
				const std::int32_t nodeIndex = static_cast<std::int32_t>(j.nodeIndex);
				WriteAnimationPod(out, nodeIndex); WriteAnimationPod(out, j.inverseBind);
			}
		}
		for (const auto& p : data.parts)
		{
			WriteAnimationPod(out, p.nodeIndex); WriteAnimationPod(out, p.skinIndex); WriteAnimationPod(out, p.skinned);
			WriteAnimationString(out, p.meshletKey); WriteAnimationPod(out, p.material);
			WriteAnimationString(out, p.baseTexture); WriteAnimationString(out, p.normalTexture); WriteAnimationString(out, p.heightTexture);
			WriteAnimationString(out, p.metallicRoughnessTexture); WriteAnimationString(out, p.occlusionTexture); WriteAnimationString(out, p.emissiveTexture);
			WriteModelVector(out, *p.vertices); WriteModelVector(out, *p.indices);
		}
		out.flush();
		if (!out.good()) { out.close(); std::filesystem::remove(temp, ec); return; }
		out.close();
		std::filesystem::remove(path, ec); ec.clear();
		std::filesystem::rename(temp, path, ec);
		if (ec) { std::filesystem::remove(temp, ec); return; }
		const auto validationDeps = BuildModelBinaryDependencies(pathUtf8);
		const auto logicalDeps = BuildModelLogicalDependencies(pathUtf8, data);
		AssetMeta::CommitCache(Win32PathUtils::Utf8ToFsPath(pathUtf8), AssetMeta::AssetType::Model,
			"model-cpu", kModelCpuCacheVersion, path, validationDeps, logicalDeps);
	}

	struct ModelCpuCacheLoadSlot
	{
		bool loading = true;
		std::shared_ptr<const ModelCpuCacheData> data;
		std::condition_variable ready;
	};

	std::mutex g_modelCpuCacheMutex;
	std::unordered_map<std::string, std::shared_ptr<const ModelCpuCacheData>> g_modelCpuMemoryCache;
	std::unordered_map<std::string, std::shared_ptr<ModelCpuCacheLoadSlot>> g_modelCpuCacheInflight;

	std::shared_ptr<const ModelCpuCacheData> TryGetModelCpuPersistentCache(const std::string& pathUtf8)
	{
		const auto lookup = ResolveModelCpuMetaCache(pathUtf8);
		const std::string key = ModelCpuMemoryKey(lookup);
		std::shared_ptr<ModelCpuCacheLoadSlot> slot;
		{
			std::unique_lock<std::mutex> lock(g_modelCpuCacheMutex);
			auto ready = g_modelCpuMemoryCache.find(key);
			if (ready != g_modelCpuMemoryCache.end()) return ready->second;

			auto inflight = g_modelCpuCacheInflight.find(key);
			if (inflight != g_modelCpuCacheInflight.end())
			{
				slot = inflight->second;
				slot->ready.wait(lock, [&slot] { return !slot->loading; });
				return slot->data;
			}

			slot = std::make_shared<ModelCpuCacheLoadSlot>();
			g_modelCpuCacheInflight.emplace(key, slot);
		}

		auto loaded = std::make_shared<ModelCpuCacheData>();
		std::shared_ptr<const ModelCpuCacheData> result;
		if (lookup.valid && ReadModelCpuPersistentFile(lookup.cachePath, *loaded))
		{
			result = loaded;
		}
		else
		{
			// v7 hash-name cache migration. If valid, promote without tinygltf re-import.
			const auto legacyPath = LegacyModelCpuPersistentCachePath(pathUtf8);
			if (ReadModelCpuPersistentFile(legacyPath, *loaded))
			{
				result = loaded;
				StoreModelCpuPersistentFile(pathUtf8, *loaded);
			}
		}

		{
			std::lock_guard<std::mutex> lock(g_modelCpuCacheMutex);
			if (result)
			{
				auto [it, inserted] = g_modelCpuMemoryCache.emplace(key, result);
				if (!inserted) result = it->second;
			}
			slot->data = result;
			slot->loading = false;
			g_modelCpuCacheInflight.erase(key);
		}
		slot->ready.notify_all();
		return result;
	}

	void ReleasePrimedModelCpuCache(const std::string& pathUtf8)
	{
		const auto lookup = ResolveModelCpuMetaCache(pathUtf8);
		const std::string key = ModelCpuMemoryKey(lookup);
		std::lock_guard<std::mutex> lock(g_modelCpuCacheMutex);
		g_modelCpuMemoryCache.erase(key);
	}

	void SetTransformTrs(Transform& t, const XMFLOAT3& p, const XMFLOAT3& r, const XMFLOAT3& s)
	{
		t.position = { p.x, p.y, p.z };
		t.rotation = { r.x, r.y, r.z };
		t.scale = { s.x, s.y, s.z };
		t.parent = nullptr;
		t.matrixMode = false;
		t.hasMatrixModeTRSSnapshot = false;
		t.dirty = true;
	}

	void ApplyModelCpuMaterialRecord(Material& dst, const ModelCpuMaterialRecord& src)
	{
		dst.SetBaseColorFactor(src.baseColor);
		dst.SetEmissive(src.emissive);
		dst.SetMetallic(src.metallic);
		dst.SetRoughness(src.roughness);
		dst.SetIOR(src.ior);
		dst.SetSpecularStrength(src.specular);
		dst.SetAOStrength(src.ao);
		dst.SetClearcoat(src.clearcoat);
		dst.SetTransmission(src.transmission);
		dst.SetParallaxHeightScale(src.parallaxHeightScale);
		dst.SetParallaxLayerRange(src.parallaxMinLayers, src.parallaxMaxLayers);
		dst.SetParallaxMaxTexCoordOffset(src.parallaxMaxOffset);
	}

	ModelCpuMaterialRecord CaptureModelCpuMaterialRecord(const Material& src)
	{
		ModelCpuMaterialRecord r{};
		r.baseColor = src.GetBaseColorFactor(); r.emissive = src.GetEmissive();
		r.metallic = src.GetMetallic(); r.roughness = src.GetRoughness(); r.ior = src.GetIOR();
		r.specular = src.GetSpecularStrength(); r.ao = src.GetAOStrength(); r.clearcoat = src.GetClearcoat(); r.transmission = src.GetTransmission();
		r.parallaxEnabled = src.IsParallaxOcclusionEnabled() ? 1u : 0u;
		r.parallaxHeightScale = src.GetParallaxHeightScale();
		r.parallaxMinLayers = src.GetParallaxMinLayers(); r.parallaxMaxLayers = src.GetParallaxMaxLayers();
		r.parallaxMaxOffset = src.GetParallaxMaxTexCoordOffset();
		return r;
	}

	bool LoadSharedTextureIntoPart(const std::string& pathUtf8, bool srgb, Texture& dst)
	{
		if (pathUtf8.empty()) return false;
		auto texture = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(pathUtf8), srgb);
		if (!texture) return false;
		dst = *texture; // shares ID3D12Resource; only a cheap SRV descriptor copy is made.
		return dst.GetSrvGpuHandle().ptr != 0;
	}

// JOINTS_0 は ReadJoints、WEIGHTS_0 は重みとして読む。

	bool ReadWeights(const tinygltf::Model& model, int accessorIndex, std::vector<XMFLOAT4>& out)
	{
		if (accessorIndex < 0) return false;
		if (accessorIndex >= (int)model.accessors.size()) return false;

		const auto& acc = model.accessors[accessorIndex];
		if (acc.type != TINYGLTF_TYPE_VEC4) return false;

		out.resize(acc.count);

		for (size_t i = 0; i < acc.count; ++i)
		{
			const uint8_t* base = AccessorElemPtr(model, acc, i);
			if (!base) return false;

			switch (acc.componentType)
			{
			case TINYGLTF_COMPONENT_TYPE_FLOAT:
			{
				const float* src = reinterpret_cast<const float*>(base);
				out[i] = XMFLOAT4(src[0], src[1], src[2], src[3]);
				break;
			}
			case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
			{
				const uint8_t* src = reinterpret_cast<const uint8_t*>(base);
				out[i] = XMFLOAT4(
					src[0] / kU8NormalizedMax,
					src[1] / kU8NormalizedMax,
					src[2] / kU8NormalizedMax,
					src[3] / kU8NormalizedMax);
				break;
			}
			case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
			{
				const uint16_t* src = reinterpret_cast<const uint16_t*>(base);
				out[i] = XMFLOAT4(
					src[0] / kU16NormalizedMax,
					src[1] / kU16NormalizedMax,
					src[2] / kU16NormalizedMax,
					src[3] / kU16NormalizedMax);
				break;
			}
			default:
				return false;
			}
		}

		return true;
	}

// JOINTS_0 を整数のボーンインデックスとして読む。
	bool ReadJoints(const tinygltf::Model& model, int accessorIndex, std::vector<XMUINT4>& out)
	{
		if (accessorIndex < 0) return false;
		if (accessorIndex >= (int)model.accessors.size()) return false;

		const auto& acc = model.accessors[accessorIndex];
		if (acc.type != TINYGLTF_TYPE_VEC4) return false;

		out.resize(acc.count);

		for (size_t i = 0; i < acc.count; ++i)
		{
			const uint8_t* base = AccessorElemPtr(model, acc, i);
			if (!base) return false;

			switch (acc.componentType)
			{
			case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
			{
				const uint8_t* src = reinterpret_cast<const uint8_t*>(base);
				out[i] = XMUINT4(
					src[0],
					src[1],
					src[2],
					src[3]);
				break;
			}
			case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
			{
				const uint16_t* src = reinterpret_cast<const uint16_t*>(base);
				out[i] = XMUINT4(
					src[0],
					src[1],
					src[2],
					src[3]);
				break;
			}
			default:
				return false;
			}
		}

		return true;
	}
}

namespace
{
	// モデル読み込み中の GPU アップロード (テクスチャ/メッシュ) を1回の待機にまとめる。
	// 既に外側でまとめている時は何もしない。
	struct UploadBatchScope
	{
		bool owner = false;
		UploadBatchScope()
		{
			auto& dx = Dx12Device::Instance();
			if (!dx.IsUploadBatchActive())
			{
				owner = true;
				dx.BeginUploadBatch();
			}
		}
		~UploadBatchScope()
		{
			if (owner) Dx12Device::Instance().EndUploadBatchAndWait();
		}
	};

	// 頂点を変換しながらモデル空間の AABB を広げる。
	struct ModelBoundsAccumulator
	{
		DirectX::XMFLOAT3 aabbMin{ FLT_MAX, FLT_MAX, FLT_MAX };
		DirectX::XMFLOAT3 aabbMax{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
		bool anyVertex = false;
		bool anySkinnedPrimitive = false;

		void AddPoint(const DirectX::XMFLOAT3& p)
		{
			aabbMin.x = (std::min)(aabbMin.x, p.x);
			aabbMin.y = (std::min)(aabbMin.y, p.y);
			aabbMin.z = (std::min)(aabbMin.z, p.z);
			aabbMax.x = (std::max)(aabbMax.x, p.x);
			aabbMax.y = (std::max)(aabbMax.y, p.y);
			aabbMax.z = (std::max)(aabbMax.z, p.z);
		}
	};

	// glTF ノードのローカル行列 (matrix 指定、または TRS)。
	DirectX::XMMATRIX GltfNodeLocalMatrix(const tinygltf::Node& n)
	{
		using namespace DirectX;
		if (!n.matrix.empty())
		{
			XMFLOAT4X4 mtx(
				(float)n.matrix[0], (float)n.matrix[1], (float)n.matrix[2], (float)n.matrix[3],
				(float)n.matrix[4], (float)n.matrix[5], (float)n.matrix[6], (float)n.matrix[7],
				(float)n.matrix[8], (float)n.matrix[9], (float)n.matrix[10], (float)n.matrix[11],
				(float)n.matrix[12], (float)n.matrix[13], (float)n.matrix[14], (float)n.matrix[15]);
			return XMLoadFloat4x4(&mtx);
		}
		XMMATRIX S = XMMatrixIdentity();
		XMMATRIX R = XMMatrixIdentity();
		XMMATRIX T = XMMatrixIdentity();
		if (!n.scale.empty())
			S = XMMatrixScaling((float)n.scale[0], (float)n.scale[1], (float)n.scale[2]);
		if (!n.rotation.empty())
			R = XMMatrixRotationQuaternion(XMVectorSet((float)n.rotation[0], (float)n.rotation[1], (float)n.rotation[2], (float)n.rotation[3]));
		if (!n.translation.empty())
			T = XMMatrixTranslation((float)n.translation[0], (float)n.translation[1], (float)n.translation[2]);
		return S * R * T;
	}

	// 画像名から Height / 視差用の画像らしいかを判定する (glTF に Height の枠がないため Occlusion 枠に入っていることがある)。
	bool GltfTextureNameLooksLikeHeight(const tinygltf::Model& model, int textureIndex)
	{
		if (textureIndex < 0 || textureIndex >= (int)model.textures.size()) return false;
		const int srcIndex = model.textures[textureIndex].source;
		if (srcIndex < 0 || srcIndex >= (int)model.images.size()) return false;
		std::string name = model.images[srcIndex].uri;
		std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)std::tolower(c); });
		return name.find("height") != std::string::npos
			|| name.find("disp") != std::string::npos
			|| name.find("displacement") != std::string::npos
			|| name.find("parallax") != std::string::npos
			|| name.find("pom") != std::string::npos;
	}

	// glTF 拡張のスカラー値。無ければ既定値を使い、範囲に収める。
	float GltfExtensionOrDefault(const tinygltf::Material& mat, const char* extension, const char* key, float fallback, float minValue, float maxValue)
	{
		double value = 0.0;
		if (ReadGltfExtensionNumber(mat, extension, key, value))
			return ClampFloat((float)value, minValue, maxValue);
		return fallback;
	}

	// glTF には深度テクスチャの枠がないので、材質の extras.parallax に書く。
	//   "extras": { "parallax": { "texture": <textures の番号>, "heightScale": UV単位の深さ, "maxOffset": UVのずれの上限,
	//                             "minLayers": 8, "maxLayers": 24 } }
	// 画像は 黒 = 表面 / 白 = 一番深い所。Docs/ModelScripts/add_surface_detail.py が書き込む。
	struct GltfParallaxInfo
	{
		int textureIndex = -1;
		float heightScale = 0.015f;
		float minLayers = 8.0f;
		float maxLayers = 24.0f;
		float maxOffset = 0.01f;
	};

	GltfParallaxInfo ReadGltfParallax(const tinygltf::Material& mat)
	{
		GltfParallaxInfo info{};
		if (!mat.extras.IsObject() || !mat.extras.Has("parallax")) return info;
		const tinygltf::Value& parallax = mat.extras.Get("parallax");
		if (!parallax.IsObject()) return info;
		const auto number = [&parallax](const char* key, float fallback, float minValue, float maxValue)
		{
			if (!parallax.Has(key) || !parallax.Get(key).IsNumber()) return fallback;
			return ClampFloat(static_cast<float>(parallax.Get(key).GetNumberAsDouble()), minValue, maxValue);
		};
		if (parallax.Has("texture") && parallax.Get("texture").IsNumber())
			info.textureIndex = parallax.Get("texture").GetNumberAsInt();
		info.heightScale = number("heightScale", info.heightScale, 0.0f, 0.2f);
		info.minLayers = number("minLayers", info.minLayers, 1.0f, 64.0f);
		info.maxLayers = number("maxLayers", info.maxLayers, info.minLayers, 64.0f);
		info.maxOffset = number("maxOffset", info.maxOffset, 0.0f, 0.2f);
		return info;
	}
}

// glTF ファイルから ModelData を組み立てる手順。ModelData はデータだけを持ち、読み込み方はここに置く。
// 永続 CPU キャッシュ (.modelcpu) があれば tinygltf を使わずに復元し、無ければ glTF から読んでキャッシュを作る。
class ModelGltfImporter
{
	using MeshPart = ModelData::MeshPart;

public:
	ModelGltfImporter(ModelData& model, ID3D12Device* dev, const std::string& pathUtf8)
		: m_model(model), m_dev(dev), m_path(pathUtf8)
	{
	}

	bool TryRestoreFromCpuCache();
	bool ImportFromSource();

private:
	void LoadNodes(const tinygltf::Model& model);
	void LoadSkins(const tinygltf::Model& model);
	void BuildMeshParts(const tinygltf::Model& model);
	// 1つの primitive から MeshPart を作る。作れなかった (三角形でない・データ不足など) 時は false。
	bool BuildMeshPart(const tinygltf::Model& model, size_t nodeIndex, size_t primitiveIndex,
		DirectX::FXMMATRIX nodeWorldAbs, MeshPart& outPart, ModelCpuPartRecord& outRecord);
	void LoadPartMaterial(const tinygltf::Model& model, int materialIndex, MeshPart& part, ModelCpuPartRecord& record);
	bool LoadMaterialTexture(const tinygltf::Model& model, int textureIndex, Texture& dst, bool srgb, std::string& outSourcePath);
	void ApplyBounds();
	void LoadAnimations(const tinygltf::Model& model);
	void StoreCpuCache();

	ModelData& m_model;
	ID3D12Device* m_dev = nullptr;
	const std::string& m_path;
	std::string m_baseDir;
	std::vector<ModelCpuPartRecord> m_partRecords;
	ModelBoundsAccumulator m_bounds;
};

void ModelData::ResetLoadedState()
{
	m_nodes.clear();
	m_meshParts.clear();
	m_skins.clear();
	m_animations.clear();
	m_hasSkinned = false;
	m_hasBounds = false;
	m_boundsCenter = { 0.0f, 0.0f, 0.0f };
	m_boundsExtents = { 0.0f, 0.0f, 0.0f };
	m_boundsRadius = 0.0f;
}

bool ModelData::LoadFromGltf(ID3D12Device* dev, ID3D12CommandQueue* queue, const std::string& pathUtf8)
{
	(void)queue; // texture uploads are shared through AssetsDX12/Dx12Device in v7.
	m_path = pathUtf8;
	ResetLoadedState();

	ModelGltfImporter importer(*this, dev, pathUtf8);
	if (importer.TryRestoreFromCpuCache()) return true;
	return importer.ImportFromSource();
}

bool ModelGltfImporter::TryRestoreFromCpuCache()
{
	// 永続コンパイル済みキャッシュから CPU 側のモデル構造を復元する。
	// tinygltf の読込・accessor 変換・接線生成・ノード/スキン解析が要らない。
	const auto cpuCache = TryGetModelCpuPersistentCache(m_path);
	if (!cpuCache) return false;
	PersistentAnimationImportSource persistentAnimations{};
	if (!TryLoadAnimationImportPersistentCache(m_path, persistentAnimations)) return false;

	UploadBatchScope uploadBatch;
	m_model.m_nodes.resize(cpuCache->nodes.size());
	for (std::size_t i = 0; i < cpuCache->nodes.size(); ++i)
	{
		const auto& src = cpuCache->nodes[i];
		auto& dst = m_model.m_nodes[i];
		dst.name = src.name;
		SetTransformTrs(dst.localDefault, src.position, src.rotation, src.scale);
		dst.local = dst.localDefault;
		dst.world = src.world;
		dst.parent = src.parent;
		dst.children.clear(); dst.children.reserve(src.children.size());
		for (const std::int32_t child : src.children) dst.children.push_back(static_cast<int>(child));
		dst.meshPartStart = src.meshPartStart;
		dst.meshPartCount = src.meshPartCount;
		dst.skinIndex = src.skinIndex;
	}
	m_model.m_skins = cpuCache->skins;
	m_model.m_meshParts.reserve(cpuCache->parts.size());
	bool gpuOk = true;
	for (const auto& src : cpuCache->parts)
	{
		MeshPart part{};
		if (!part.mesh.CreateFromSharedCpuData(m_dev, src.vertices, src.indices, src.meshletKey))
		{
			gpuOk = false;
			break;
		}
		part.nodeIndex = src.nodeIndex;
		part.skinIndex = src.skinIndex;
		part.skinned = src.skinned != 0;
		ApplyModelCpuMaterialRecord(part.material, src.material);
		if (LoadSharedTextureIntoPart(src.baseTexture, true, part.texture)) part.material.SetBaseColorTexture(&part.texture);
		if (LoadSharedTextureIntoPart(src.normalTexture, false, part.normalTexture)) part.material.SetNormalTexture(&part.normalTexture);
		if (LoadSharedTextureIntoPart(src.heightTexture, false, part.heightTexture))
		{
			part.material.SetHeightTexture(&part.heightTexture);
			part.material.EnableParallaxOcclusion(src.material.parallaxEnabled != 0u);
		}
		if (LoadSharedTextureIntoPart(src.metallicRoughnessTexture, false, part.metallicRoughnessTexture)) part.material.SetMetallicRoughnessTexture(&part.metallicRoughnessTexture);
		if (LoadSharedTextureIntoPart(src.occlusionTexture, false, part.occlusionTexture)) part.material.SetOcclusionTexture(&part.occlusionTexture);
		if (LoadSharedTextureIntoPart(src.emissiveTexture, true, part.emissiveTexture)) part.material.SetEmissiveTexture(&part.emissiveTexture);
		m_model.m_meshParts.push_back(std::move(part));
	}
	if (!gpuOk)
	{
		// キャッシュ内容は検証を通ったが GPU 再構築に失敗した。中途半端なモデルを残さず、glTF からの読込へ戻す。
		m_model.ResetLoadedState();
		ReleasePrimedModelCpuCache(m_path);
		return false;
	}

	m_model.m_boundsCenter = cpuCache->boundsCenter;
	m_model.m_boundsExtents = cpuCache->boundsExtents;
	m_model.m_boundsRadius = cpuCache->boundsRadius;
	m_model.m_hasBounds = cpuCache->hasBounds != 0;
	m_model.m_hasSkinned = cpuCache->hasSkinned != 0;
	m_model.m_animations = std::move(persistentAnimations.clips);
	// Mesh がキャッシュの CPU 形状を shared_ptr で引き取った。キャッシュ側の参照を外し、Mesh だけが持つようにする。
	ReleasePrimedModelCpuCache(m_path);
	return true;
}

bool ModelGltfImporter::ImportFromSource()
{
	tinygltf::Model model;
	tinygltf::TinyGLTF loader;
	std::string err, warn;
	const bool binary = m_path.size() >= 4 && m_path.substr(m_path.size() - 4) == ".glb";
	const bool ok = binary
		? loader.LoadBinaryFromFile(&model, &err, &warn, m_path)
		: loader.LoadASCIIFromFile(&model, &err, &warn, m_path);
	if (!ok) return false;

	UploadBatchScope uploadBatch;
	LoadNodes(model);
	LoadSkins(model);
	BuildMeshParts(model);
	ApplyBounds();
	LoadAnimations(model);
	// 次の起動では GPU 資源だけを作り直せるよう、全パートを記録できた時だけ CPU キャッシュへ書き出す。
	if (m_partRecords.size() == m_model.m_meshParts.size())
		StoreCpuCache();
	return true;
}

void ModelGltfImporter::LoadNodes(const tinygltf::Model& model)
{
	auto& nodes = m_model.m_nodes;
	nodes.resize(model.nodes.size());
	for (size_t i = 0; i < model.nodes.size(); ++i)
	{
		nodes[i].parent = -1;
		nodes[i].meshPartStart = -1;
		nodes[i].meshPartCount = 0;
		nodes[i].skinIndex = -1;

		const auto& n = model.nodes[i];
		nodes[i].name = n.name;

		// ローカル行列を分解して既定 Transform に保存する。
		const DirectX::XMMATRIX M = GltfNodeLocalMatrix(n);
		DecomposeMatrix(M, nodes[i].localDefault);
		nodes[i].local = nodes[i].localDefault;
		DirectX::XMStoreFloat4x4(&nodes[i].world, M);

		for (int c : n.children) { nodes[i].children.push_back(c); nodes[c].parent = (int)i; }
		if (n.skin >= 0) { nodes[i].skinIndex = n.skin; m_model.m_hasSkinned = true; }
	}
}

void ModelGltfImporter::LoadSkins(const tinygltf::Model& model)
{
	auto& skins = m_model.m_skins;
	skins.resize(model.skins.size());
	for (size_t i = 0; i < model.skins.size(); ++i)
	{
		const auto& s = model.skins[i];
		skins[i].skeletonRoot = s.skeleton;

		// glTF の joint ノード index から Joint 情報へ変換する。
		skins[i].joints.clear();
		skins[i].joints.resize(s.joints.size());
		for (size_t j = 0; j < s.joints.size(); ++j)
		{
			skins[i].joints[j].nodeIndex = s.joints[j];
			DirectX::XMStoreFloat4x4(&skins[i].joints[j].inverseBind, DirectX::XMMatrixIdentity());
		}

		// inverseBindMatrices を各 Joint に反映する (MAT4 / float 以外の形式は無視して単位行列のまま)。
		if (s.inverseBindMatrices < 0) continue;
		const auto& acc = model.accessors[s.inverseBindMatrices];
		if (acc.type != TINYGLTF_TYPE_MAT4 || acc.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT) continue;

		const size_t count = acc.count;
		if (skins[i].joints.size() < count)
			skins[i].joints.resize(count);
		for (size_t k = 0; k < count; ++k)
		{
			const float* m = reinterpret_cast<const float*>(AccessorElemPtr(model, acc, k));
			if (!m) continue;
			skins[i].joints[k].inverseBind = DirectX::XMFLOAT4X4(
				m[0], m[1], m[2], m[3],
				m[4], m[5], m[6], m[7],
				m[8], m[9], m[10], m[11],
				m[12], m[13], m[14], m[15]);
		}
	}

	// 全スキンの Joint を1本のボーン配列に並べた時の、各スキンの先頭位置。
	size_t running = 0;
	for (auto& sk : skins)
	{
		sk.jointOffset = running;
		running += sk.joints.size();
	}
}

void ModelGltfImporter::BuildMeshParts(const tinygltf::Model& model)
{
	m_baseDir = GetDirectory(m_path);
	auto& nodes = m_model.m_nodes;

	// 視錐台カリング用の境界は、既定ポーズでのノードの絶対行列 (local * parentWorld) で求める。
	std::vector<DirectX::XMMATRIX> nodeAbsWorld(nodes.size());
	std::vector<uint8_t> nodeAbsDone(nodes.size(), 0);
	std::function<const DirectX::XMMATRIX& (int)> calcAbsWorld = [&](int idx) -> const DirectX::XMMATRIX&
		{
			if (nodeAbsDone[idx]) return nodeAbsWorld[idx];
			DirectX::XMMATRIX local = DirectX::XMLoadFloat4x4(&nodes[idx].world);
			if (nodes[idx].parent >= 0)
				local = local * calcAbsWorld(nodes[idx].parent);
			nodeAbsWorld[idx] = local;
			nodeAbsDone[idx] = 1;
			return nodeAbsWorld[idx];
		};

	size_t estimate = 0;
	for (const auto& n : model.nodes)
	{
		if (n.mesh >= 0) estimate += model.meshes[n.mesh].primitives.size();
	}
	if (estimate)
	{
		m_model.m_meshParts.reserve(estimate);
		m_partRecords.reserve(estimate);
	}

	for (size_t ni = 0; ni < model.nodes.size(); ++ni)
	{
		const auto& n = model.nodes[ni];
		if (n.mesh < 0) continue;

		const DirectX::XMMATRIX nodeWorldAbs = calcAbsWorld((int)ni);
		const int start = (int)m_model.m_meshParts.size();
		for (size_t primitiveIndex = 0; primitiveIndex < model.meshes[n.mesh].primitives.size(); ++primitiveIndex)
		{
			MeshPart part{};
			ModelCpuPartRecord record{};
			if (!BuildMeshPart(model, ni, primitiveIndex, nodeWorldAbs, part, record)) continue;

			// MeshPart のムーブはマテリアルのテクスチャ参照も新しい位置へ付け替える。
			m_model.m_meshParts.push_back(std::move(part));
			const MeshPart& stored = m_model.m_meshParts.back();

			// 永続化するのは CPU 側の状態だけ。GPU オブジェクト/ディスクリプタはプロセスごとに作り直す。
			record.material = CaptureModelCpuMaterialRecord(stored.material);
			record.vertices = std::make_shared<std::vector<SimpleVertex>>(stored.mesh.GetCpuVertices());
			record.indices = std::make_shared<std::vector<std::uint32_t>>(stored.mesh.GetCpuIndices());
			m_partRecords.push_back(std::move(record));
		}
		nodes[ni].meshPartStart = start;
		nodes[ni].meshPartCount = (int)m_model.m_meshParts.size() - start;
	}
}

bool ModelGltfImporter::BuildMeshPart(const tinygltf::Model& model, size_t nodeIndex, size_t primitiveIndex,
	DirectX::FXMMATRIX nodeWorldAbs, MeshPart& outPart, ModelCpuPartRecord& outRecord)
{
	using namespace DirectX;
	const auto& n = model.nodes[nodeIndex];
	const auto& prim = model.meshes[n.mesh].primitives[primitiveIndex];
	if (prim.mode != -1 && prim.mode != TINYGLTF_MODE_TRIANGLES) return false;

	auto itPos = prim.attributes.find("POSITION");
	if (itPos == prim.attributes.end()) return false;
	std::vector<XMFLOAT3> positions;
	if (!ReadVec3f(model, itPos->second, positions)) return false;

	const bool hasSkinAttributes = prim.attributes.count("JOINTS_0") && prim.attributes.count("WEIGHTS_0");

	// 境界を更新する。
	// glTF の skin 付き mesh は、描画時に mesh node の world を skin palette 側で一度打ち消してから、
	// object world として再適用する。ここで nodeWorldAbs をそのまま使うと、Bip001 scale=0.01 のような
	// ルート補正が AABB に二重反映され、カリング範囲だけ異様に小さくなることがある。
	const bool primitiveSkinned = hasSkinAttributes && n.skin >= 0;
	const XMMATRIX boundsWorld = primitiveSkinned ? XMMatrixIdentity() : nodeWorldAbs;
	XMFLOAT3 posMin{}, posMax{};
	if (TryGetAccessorMinMaxVec3(model, itPos->second, posMin, posMax))
	{
		// accessor の min/max から8頂点だけを変換する (全頂点変換より高速)。
		ExpandAabbByTransformedBox(m_bounds.aabbMin, m_bounds.aabbMax, posMin, posMax, boundsWorld);
		m_bounds.anyVertex = true;
	}
	else
	{
		// accessor 境界を持たないアセット向けのフォールバックとして全頂点を変換する。
		for (const auto& p : positions)
		{
			XMFLOAT3 wp{};
			XMStoreFloat3(&wp, XMVector3TransformCoord(XMLoadFloat3(&p), boundsWorld));
			m_bounds.AddPoint(wp);
		}
		m_bounds.anyVertex = m_bounds.anyVertex || !positions.empty();
	}

	std::vector<XMFLOAT3> normals;
	std::vector<XMFLOAT2> tex0;
	std::vector<XMFLOAT4> colors;
	std::vector<XMUINT4> joints;
	std::vector<XMFLOAT4> weights;
	if (prim.attributes.count("NORMAL"))     ReadVec3f(model, prim.attributes.at("NORMAL"), normals);
	if (prim.attributes.count("TEXCOORD_0")) ReadVec2f(model, prim.attributes.at("TEXCOORD_0"), tex0);
	if (prim.attributes.count("COLOR_0"))    ReadColor(model, prim.attributes.at("COLOR_0"), colors);
	if (prim.attributes.count("JOINTS_0"))   ReadJoints(model, prim.attributes.at("JOINTS_0"), joints);
	if (prim.attributes.count("WEIGHTS_0"))  ReadWeights(model, prim.attributes.at("WEIGHTS_0"), weights);

	if (hasSkinAttributes && !positions.empty())
		m_bounds.anySkinnedPrimitive = true;
	const int skinIndex = (hasSkinAttributes && n.skin >= 0) ? n.skin : -1;
	// 全スキンの Joint を1本のボーン配列にまとめているため、このスキンの先頭位置だけボーン番号をずらす。
	const UINT jointOffset = (skinIndex >= 0 && skinIndex < (int)m_model.m_skins.size())
		? (UINT)m_model.m_skins[skinIndex].jointOffset
		: 0u;

	std::vector<SimpleVertex> vertices(positions.size());
	for (size_t i = 0; i < positions.size(); ++i)
	{
		SimpleVertex& v = vertices[i];
		v.position = positions[i];
		v.normal = (i < normals.size()) ? normals[i] : XMFLOAT3(0, 1, 0);
		v.texcoord = (i < tex0.size()) ? tex0[i] : XMFLOAT2(0, 0);
		v.color = (i < colors.size()) ? colors[i] : XMFLOAT4(1, 1, 1, 1);
		if (i >= joints.size() || i >= weights.size())
		{
			v.boneIndex = XMUINT4(0, 0, 0, 0);
			v.boneWeight = XMFLOAT4(1, 0, 0, 0);
			continue;
		}

		v.boneIndex = joints[i];
		v.boneWeight = weights[i];
		v.boneIndex.x += jointOffset;
		v.boneIndex.y += jointOffset;
		v.boneIndex.z += jointOffset;
		v.boneIndex.w += jointOffset;

		// 重みの合計を 1 に正規化する。ほぼ 0 なら 0 番ボーンに全て預ける。
		XMFLOAT4& w = v.boneWeight;
		const float sum = w.x + w.y + w.z + w.w;
		if (sum > kMinBoneWeightSum)
		{
			const float inv = 1.0f / sum;
			w.x *= inv;
			w.y *= inv;
			w.z *= inv;
			w.w *= inv;
		}
		else
		{
			w = XMFLOAT4(1, 0, 0, 0);
			v.boneIndex = XMUINT4(0, 0, 0, 0);
		}
	}

	std::vector<uint32_t> indices;
	if (prim.indices >= 0)
	{
		if (!ReadIndices(model, prim.indices, indices)) return false;
	}
	else
	{
		indices.resize(vertices.size());
		for (uint32_t i = 0; i < indices.size(); ++i) indices[i] = i;
	}
	ComputeTangentsForSimpleMesh(vertices, indices);

	const std::string meshletCacheKey =
		m_path +
		"#node=" + std::to_string(nodeIndex) +
		";mesh=" + std::to_string(n.mesh) +
		";primitive=" + std::to_string(primitiveIndex) +
		";skin=" + std::to_string(n.skin);
	if (!outPart.mesh.CreateFromData(m_dev, vertices, indices, meshletCacheKey)) return false;
	outPart.nodeIndex = (int)nodeIndex;
	outPart.skinned = hasSkinAttributes;
	if (outPart.skinned && n.skin >= 0) outPart.skinIndex = n.skin;

	outRecord.nodeIndex = outPart.nodeIndex;
	outRecord.skinned = outPart.skinned ? 1u : 0u;
	outRecord.skinIndex = outPart.skinIndex;
	outRecord.meshletKey = meshletCacheKey;

	outPart.material.SetBaseColorFactor(XMFLOAT4(1, 1, 1, 1));
	if (prim.material >= 0 && prim.material < (int)model.materials.size())
		LoadPartMaterial(model, prim.material, outPart, outRecord);
	return true;
}

bool ModelGltfImporter::LoadMaterialTexture(const tinygltf::Model& model, int textureIndex, Texture& dst, bool srgb, std::string& outSourcePath)
{
	if (textureIndex < 0 || textureIndex >= (int)model.textures.size()) return false;
	const int srcIndex = model.textures[textureIndex].source;
	if (srcIndex < 0 || srcIndex >= (int)model.images.size()) return false;
	const auto& img = model.images[srcIndex];
	if (img.uri.empty()) return false;
	outSourcePath = m_baseDir + img.uri;
	return LoadSharedTextureIntoPart(outSourcePath, srgb, dst);
}

void ModelGltfImporter::LoadPartMaterial(const tinygltf::Model& model, int materialIndex, MeshPart& part, ModelCpuPartRecord& record)
{
	const auto& mat = model.materials[materialIndex];
	const auto& pbr = mat.pbrMetallicRoughness;
	Material& material = part.material;

	if (pbr.baseColorFactor.size() == 4)
	{
		material.SetBaseColorFactor(DirectX::XMFLOAT4(
			(float)pbr.baseColorFactor[0], (float)pbr.baseColorFactor[1],
			(float)pbr.baseColorFactor[2], (float)pbr.baseColorFactor[3]));
	}
	material.SetMetallic((float)pbr.metallicFactor);
	material.SetRoughness((float)pbr.roughnessFactor);
	if (mat.emissiveFactor.size() == 3)
	{
		material.SetEmissive(DirectX::XMFLOAT3(
			(float)mat.emissiveFactor[0], (float)mat.emissiveFactor[1], (float)mat.emissiveFactor[2]));
	}

	// glTF 拡張の PBR 係数。モデル側の値を編集開始値として Material に保持し、GBuffer / DeferredLighting へ同じ値を渡す。
	// 拡張が無い時は glTF の既定値 (IOR 1.5 など) を明示する。
	material.SetIOR(GltfExtensionOrDefault(mat, "KHR_materials_ior", "ior", 1.5f, 1.0f, 3.0f));
	material.SetSpecularStrength(GltfExtensionOrDefault(mat, "KHR_materials_specular", "specularFactor", 1.0f, 0.0f, 2.0f));
	material.SetAOStrength(ClampFloat((float)mat.occlusionTexture.strength, 0.0f, 2.0f));
	material.SetClearcoat(GltfExtensionOrDefault(mat, "KHR_materials_clearcoat", "clearcoatFactor", 0.0f, 0.0f, 1.0f));
	material.SetTransmission(GltfExtensionOrDefault(mat, "KHR_materials_transmission", "transmissionFactor", 0.0f, 0.0f, 1.0f));

	if (LoadMaterialTexture(model, pbr.baseColorTexture.index, part.texture, true, record.baseTexture))
		material.SetBaseColorTexture(&part.texture);
	else if (!record.baseTexture.empty())
		Debug::Logger::Instance().Warn("Model", "LoadFromGltf texture load failed: %s", record.baseTexture.c_str());

	if (LoadMaterialTexture(model, mat.normalTexture.index, part.normalTexture, false, record.normalTexture))
		material.SetNormalTexture(&part.normalTexture);
	if (LoadMaterialTexture(model, pbr.metallicRoughnessTexture.index, part.metallicRoughnessTexture, false, record.metallicRoughnessTexture))
		material.SetMetallicRoughnessTexture(&part.metallicRoughnessTexture);
	if (LoadMaterialTexture(model, mat.occlusionTexture.index, part.occlusionTexture, false, record.occlusionTexture))
		material.SetOcclusionTexture(&part.occlusionTexture);
	if (LoadMaterialTexture(model, mat.emissiveTexture.index, part.emissiveTexture, true, record.emissiveTexture))
		material.SetEmissiveTexture(&part.emissiveTexture);
	if (const GltfParallaxInfo parallax = ReadGltfParallax(mat);
		LoadMaterialTexture(model, parallax.textureIndex, part.heightTexture, false, record.heightTexture))
	{
		material.SetHeightTexture(&part.heightTexture);
		material.SetParallaxHeightScale(parallax.heightScale);
		material.SetParallaxLayerRange(parallax.minLayers, parallax.maxLayers);
		material.SetParallaxMaxTexCoordOffset(parallax.maxOffset);
		material.EnableParallaxOcclusion(true);
	}
	else if (GltfTextureNameLooksLikeHeight(model, mat.occlusionTexture.index)
		&& LoadMaterialTexture(model, mat.occlusionTexture.index, part.heightTexture, false, record.heightTexture))
	{
		material.SetHeightTexture(&part.heightTexture);
		material.EnableParallaxOcclusion(false);
	}
}

void ModelGltfImporter::ApplyBounds()
{
	if (!m_bounds.anyVertex)
	{
		m_model.m_hasBounds = false;
		m_model.m_boundsCenter = { 0.0f, 0.0f, 0.0f };
		m_model.m_boundsRadius = 0.0f;
		return;
	}
	const auto& aabbMin = m_bounds.aabbMin;
	const auto& aabbMax = m_bounds.aabbMax;
	m_model.m_boundsCenter = DirectX::XMFLOAT3(
		(aabbMin.x + aabbMax.x) * 0.5f,
		(aabbMin.y + aabbMax.y) * 0.5f,
		(aabbMin.z + aabbMax.z) * 0.5f);
	const DirectX::XMVECTOR c = DirectX::XMLoadFloat3(&m_model.m_boundsCenter);
	const DirectX::XMVECTOR mx = DirectX::XMLoadFloat3(&aabbMax);
	m_model.m_boundsRadius = DirectX::XMVectorGetX(DirectX::XMVector3Length(DirectX::XMVectorSubtract(mx, c)));
	// AABB の半サイズも残す。境界球では細長いモデルに合わないため。
	m_model.m_boundsExtents = DirectX::XMFLOAT3(
		(aabbMax.x - aabbMin.x) * 0.5f,
		(aabbMax.y - aabbMin.y) * 0.5f,
		(aabbMax.z - aabbMin.z) * 0.5f);
	m_model.m_hasBounds = true;
	// スキンメッシュはアニメーションで既定ポーズからはみ出すので、少し大きめに取る。
	if (m_bounds.anySkinnedPrimitive)
		m_model.m_boundsRadius *= 1.2f;
}

void ModelGltfImporter::LoadAnimations(const tinygltf::Model& model)
{
	// アニメーションクリップは glTF が変わらなければ同じ結果になる。accessor の走査は重いので、
	// 永続キャッシュがあれば使い、無ければ作って保存する (Visual Studio の F5 直後の起動を速くするため)。
	PersistentAnimationImportSource persistentAnimations{};
	if (!TryLoadAnimationImportPersistentCache(m_path, persistentAnimations))
	{
		persistentAnimations = BuildPersistentAnimationImportSource(model);
		StoreAnimationImportPersistentCache(m_path, persistentAnimations);
	}
	m_model.m_animations = std::move(persistentAnimations.clips);
}

void ModelGltfImporter::StoreCpuCache()
{
	auto compiled = std::make_shared<ModelCpuCacheData>();
	compiled->nodes.reserve(m_model.m_nodes.size());
	for (const auto& src : m_model.m_nodes)
	{
		ModelCpuNodeRecord dst{};
		dst.name = src.name;
		dst.position = { src.localDefault.position.x, src.localDefault.position.y, src.localDefault.position.z };
		dst.rotation = { src.localDefault.rotation.x, src.localDefault.rotation.y, src.localDefault.rotation.z };
		dst.scale = { src.localDefault.scale.x, src.localDefault.scale.y, src.localDefault.scale.z };
		dst.world = src.world;
		dst.parent = static_cast<std::int32_t>(src.parent);
		dst.children.reserve(src.children.size());
		for (const int child : src.children) dst.children.push_back(static_cast<std::int32_t>(child));
		dst.meshPartStart = static_cast<std::int32_t>(src.meshPartStart);
		dst.meshPartCount = static_cast<std::int32_t>(src.meshPartCount);
		dst.skinIndex = static_cast<std::int32_t>(src.skinIndex);
		compiled->nodes.push_back(std::move(dst));
	}
	compiled->skins = m_model.m_skins;
	compiled->parts = std::move(m_partRecords);
	compiled->boundsCenter = m_model.m_boundsCenter;
	compiled->boundsExtents = m_model.m_boundsExtents;
	compiled->boundsRadius = m_model.m_boundsRadius;
	compiled->hasBounds = m_model.m_hasBounds ? 1u : 0u;
	compiled->hasSkinned = m_model.m_hasSkinned ? 1u : 0u;
	StoreModelCpuPersistentFile(m_path, *compiled);
}

bool ModelData::PrimePersistentCpuCache(const std::string& pathUtf8)
{
	if (pathUtf8.empty()) return false;
	const auto cpuCache = TryGetModelCpuPersistentCache(pathUtf8);
	if (!cpuCache) return false;

	// A valid .modelcpu alone was not enough for the runtime fast path: LoadFromGltf also
	// requires the persistent animation-import cache. On a fresh Project1 process this used
	// to make the main thread fall back to tinygltf even though geometry was already compiled.
	// Build only the animation cache here on the CPU warmup worker when it is missing.
	PersistentAnimationImportSource animationData{};
	if (!TryLoadAnimationImportPersistentCache(pathUtf8, animationData))
	{
		std::string error;
		std::string warning;
		if (const auto sourceDocument = LoadGltfAnimationDocumentCached(pathUtf8, error, warning))
		{
			animationData = BuildPersistentAnimationImportSource(*sourceDocument);
			StoreAnimationImportPersistentCache(pathUtf8, animationData);
		}
	}
	return true;
}

bool ModelData::LoadFromGltf(const std::string& pathUtf8)
{
	auto& devMgr = Dx12Device::Instance();
	auto* dev = devMgr.GetDevice();
	auto* queue = devMgr.GetCommandQueue();
	if (!dev || !queue) return false;

	return LoadFromGltf(dev, queue, pathUtf8);
}

namespace
{
	// 取り込み元ノード → 対象モデルのノード。名前が完全一致しなければ正規化した名前で探す。見つからなければ -1。
	template <class Nodes>
	std::vector<int> BuildRetargetNodeMap(const Nodes& targetNodes, const std::vector<std::string>& sourceNodeNames)
	{
		std::unordered_map<std::string, int> exactTargetNodes;
		std::unordered_map<std::string, int> normalizedTargetNodes;
		exactTargetNodes.reserve(targetNodes.size());
		normalizedTargetNodes.reserve(targetNodes.size());
		for (int i = 0; i < static_cast<int>(targetNodes.size()); ++i)
		{
			const std::string& name = targetNodes[static_cast<size_t>(i)].name;
			if (!name.empty()) exactTargetNodes.emplace(name, i);
			const std::string key = NormalizeRetargetNodeName(name);
			if (!key.empty()) normalizedTargetNodes.emplace(key, i); // 先に見つかったノードを優先する
		}

		std::vector<int> sourceToTarget(sourceNodeNames.size(), -1);
		for (size_t i = 0; i < sourceNodeNames.size(); ++i)
		{
			if (auto exact = exactTargetNodes.find(sourceNodeNames[i]); exact != exactTargetNodes.end())
			{
				sourceToTarget[i] = exact->second;
				continue;
			}
			const std::string key = NormalizeRetargetNodeName(sourceNodeNames[i]);
			if (key.empty()) continue;
			if (auto normalized = normalizedTargetNodes.find(key); normalized != normalizedTargetNodes.end())
				sourceToTarget[i] = normalized->second;
		}
		return sourceToTarget;
	}

	// Blender/FBX経由では同じSkeletonでもmとcmでボーン平行移動が異なることがある。
	// 対応する既定ボーン長の中央値を使い、Animationのtranslationだけを安全に補正する。
	template <class Nodes>
	float DetectRetargetTranslationScale(const Nodes& targetNodes, const PersistentAnimationImportSource& source,
		const std::vector<int>& sourceToTarget)
	{
		const auto length = [](const XMFLOAT3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); };
		std::vector<float> scaleRatios;
		scaleRatios.reserve(source.nodeNames.size());
		for (size_t sourceNodeIndex = 0; sourceNodeIndex < source.nodeNames.size(); ++sourceNodeIndex)
		{
			const int targetNodeIndex = sourceToTarget[sourceNodeIndex];
			if (targetNodeIndex < 0 || targetNodeIndex >= static_cast<int>(targetNodes.size())) continue;
			if (source.rootFlags[sourceNodeIndex] != 0u) continue;

			const float sourceLength = length(source.nodeTranslations[sourceNodeIndex]);
			const float targetLength = length(targetNodes[static_cast<size_t>(targetNodeIndex)].localDefault.position);
			if (sourceLength <= 0.00001f || targetLength <= 0.00001f) continue;
			const float ratio = targetLength / sourceLength;
			if (std::isfinite(ratio) && ratio >= 0.0001f && ratio <= 10000.0f) scaleRatios.push_back(ratio);
		}
		if (scaleRatios.empty()) return 1.0f;

		std::sort(scaleRatios.begin(), scaleRatios.end());
		const size_t middle = scaleRatios.size() / 2;
		return (scaleRatios.size() % 2) != 0
			? scaleRatios[middle]
			: (scaleRatios[middle - 1] + scaleRatios[middle]) * 0.5f;
	}

	// 動いているノードのうち、対象モデルに対応があるもの / 無いものを数える。
	void CountAnimatedNodeMatches(const PersistentAnimationImportSource& source, const std::vector<int>& sourceToTarget,
		ModelData::AnimationImportReport& report)
	{
		std::unordered_set<int> animatedSourceNodes;
		for (const auto& clip : source.clips)
		{
			for (const auto& track : clip.tracks) animatedSourceNodes.insert(track.first);
		}
		report.sourceAnimatedNodeCount = static_cast<int>(animatedSourceNodes.size());
		for (const int sourceNodeIndex : animatedSourceNodes)
		{
			const bool inRange = sourceNodeIndex >= 0 && sourceNodeIndex < static_cast<int>(sourceToTarget.size());
			if (inRange && sourceToTarget[static_cast<size_t>(sourceNodeIndex)] >= 0)
			{
				++report.matchedAnimatedNodeCount;
				continue;
			}
			++report.missingAnimatedNodeCount;
			if (report.missingNodeNames.size() < 64 &&
				sourceNodeIndex >= 0 && sourceNodeIndex < static_cast<int>(source.nodeNames.size()))
			{
				report.missingNodeNames.push_back(source.nodeNames[static_cast<size_t>(sourceNodeIndex)]);
			}
		}
	}

	// 1クリップを対象モデルのノード番号へ写す。取り込む成分 (T/R/S) とルートモーションは options に従う。
	ModelData::AnimationClip RemapAnimationClip(const ModelData::AnimationClip& sourceClip,
		const PersistentAnimationImportSource& source, const std::vector<int>& sourceToTarget,
		const ModelData::AnimationImportOptions& options, float translationScale)
	{
		ModelData::AnimationClip remapped;
		remapped.name = options.simplifyClipNames ? SimplifyRetargetClipName(sourceClip.name) : sourceClip.name;
		if (remapped.name.empty()) remapped.name = sourceClip.name.empty() ? "Animation" : sourceClip.name;
		remapped.duration = sourceClip.duration;

		const bool scaleTranslation = std::fabs(translationScale - 1.0f) > 0.000001f;
		for (const auto& [sourceNodeIndex, sourceTrack] : sourceClip.tracks)
		{
			if (sourceNodeIndex < 0 || sourceNodeIndex >= static_cast<int>(sourceToTarget.size())) continue;
			const int targetNodeIndex = sourceToTarget[static_cast<size_t>(sourceNodeIndex)];
			if (targetNodeIndex < 0) continue;

			ModelData::AnimTrack targetTrack;
			if (options.includeTranslation && (options.keepRootMotion || source.rootFlags[static_cast<size_t>(sourceNodeIndex)] == 0u))
			{
				targetTrack.timesT = sourceTrack.timesT;
				targetTrack.valuesT = sourceTrack.valuesT;
				if (scaleTranslation)
				{
					for (auto& value : targetTrack.valuesT)
					{
						value.x *= translationScale;
						value.y *= translationScale;
						value.z *= translationScale;
					}
				}
			}
			if (options.includeRotation)
			{
				targetTrack.timesR = sourceTrack.timesR;
				targetTrack.valuesR = sourceTrack.valuesR;
			}
			if (options.includeScale)
			{
				targetTrack.timesS = sourceTrack.timesS;
				targetTrack.valuesS = sourceTrack.valuesS;
			}
			if (!targetTrack.timesT.empty() || !targetTrack.timesR.empty() || !targetTrack.timesS.empty())
				remapped.tracks[targetNodeIndex] = std::move(targetTrack);
		}
		return remapped;
	}
}

bool ModelData::ImportAnimationsFromGltf(const std::string& pathUtf8,
	const AnimationImportOptions& options,
	AnimationImportReport* report)
{
	AnimationImportReport localReport{};
	const auto finish = [&](bool result)
	{
		if (report) *report = localReport;
		return result;
	};

	if (pathUtf8.empty())
	{
		localReport.error = "Animation source path is empty.";
		return finish(false);
	}
	if (m_nodes.empty())
	{
		localReport.error = "Target model has no nodes.";
		return finish(false);
	}

	PersistentAnimationImportSource sourceData{};
	if (!TryLoadAnimationImportPersistentCache(pathUtf8, sourceData))
	{
		std::string error;
		std::string warning;
		const std::shared_ptr<const tinygltf::Model> sourceDocument = LoadGltfAnimationDocumentCached(pathUtf8, error, warning);
		localReport.warning = warning;
		if (!sourceDocument)
		{
			localReport.error = error.empty() ? "Failed to load animation glTF/glb." : error;
			return finish(false);
		}
		sourceData = BuildPersistentAnimationImportSource(*sourceDocument);
		StoreAnimationImportPersistentCache(pathUtf8, sourceData);
	}

	localReport.sourceClipCount = static_cast<int>(sourceData.clips.size());
	if (sourceData.clips.empty())
	{
		localReport.error = "Animation source contains no animations.";
		return finish(false);
	}

	const std::vector<int> sourceToTarget = BuildRetargetNodeMap(m_nodes, sourceData.nodeNames);
	CountAnimatedNodeMatches(sourceData, sourceToTarget, localReport);

	const float detectedTranslationScale = options.autoTranslationScale
		? DetectRetargetTranslationScale(m_nodes, sourceData, sourceToTarget)
		: 1.0f;
	const float manualTranslationScale = std::isfinite(options.translationScale)
		? ClampFloat(options.translationScale, 0.0001f, 10000.0f)
		: 1.0f;
	const float translationScale = ClampFloat(detectedTranslationScale * manualTranslationScale, 0.0001f, 10000.0f);
	localReport.appliedTranslationScale = translationScale;

	std::vector<AnimationClip> previousAnimations;
	if (options.replaceExisting)
	{
		// Keep rollback state without deep-copying every animation track. Large humanoid
		// models can contain 100+ clips, so copying here made Scene LoadData unexpectedly expensive.
		previousAnimations = std::move(m_animations);
		m_animations.clear();
	}

	// 名前 → クリップ番号。100本以上のクリップで線形探索を繰り返さない。
	std::unordered_map<std::string, size_t> clipIndexByName;
	clipIndexByName.reserve(m_animations.size() + sourceData.clips.size());
	for (size_t i = 0; i < m_animations.size(); ++i) clipIndexByName.emplace(m_animations[i].name, i);
	const auto makeUniqueName = [&](const std::string& base)
	{
		for (int suffix = 2; suffix < 10000; ++suffix)
		{
			std::string candidate = base + "_" + std::to_string(suffix);
			if (clipIndexByName.find(candidate) == clipIndexByName.end()) return candidate;
		}
		return base + "_Copy";
	};

	for (const auto& sourceClip : sourceData.clips)
	{
		AnimationClip remapped = RemapAnimationClip(sourceClip, sourceData, sourceToTarget, options, translationScale);
		if (remapped.tracks.empty())
		{
			++localReport.skippedClipCount;
			continue;
		}

		++localReport.importedClipCount;
		const auto duplicate = clipIndexByName.find(remapped.name);
		if (duplicate != clipIndexByName.end() && options.overwriteDuplicateNames)
		{
			m_animations[duplicate->second] = std::move(remapped);
			++localReport.replacedClipCount;
			continue;
		}
		if (duplicate != clipIndexByName.end()) remapped.name = makeUniqueName(remapped.name);
		clipIndexByName.emplace(remapped.name, m_animations.size());
		m_animations.push_back(std::move(remapped));
	}

	if (localReport.importedClipCount <= 0)
	{
		if (options.replaceExisting) m_animations = std::move(previousAnimations);
		localReport.error = "No animation tracks matched the target skeleton.";
		return finish(false);
	}
	return finish(true);
}

void ModelWork::Update(float deltaTime)
{
	if (!m_spData) return;
	const float dt = std::isfinite(deltaTime) ? (std::max)(0.0f, deltaTime) : 0.0f;

	if (!m_hasPrevPose)
	{
		m_prevMeshWorlds = m_meshWorlds;
		m_prevSkinMatrices = m_skinMatrices;
		m_hasPrevPose = true;
	}
	else
	{
		m_prevMeshWorlds = m_meshWorlds;
		m_prevSkinMatrices = m_skinMatrices;
	}

	// Overlay Layerは基礎Animationとは別時計で進める。
	if (m_layerActive && m_layerAnimationIndex >= 0 &&
		m_layerAnimationIndex < static_cast<int>(m_spData->m_animations.size()))
	{
		const float nextLayerTime = m_layerTime + dt * m_layerSpeed;
		m_layerTime = NormalizeAnimationTime(
			m_layerAnimationIndex,
			nextLayerTime,
			m_layerLoop);
		if (m_layerHoldLastFrame && !m_layerLoop)
		{
			const float duration = m_spData->m_animations[static_cast<size_t>(m_layerAnimationIndex)].duration;
			if (duration > 0.0f && nextLayerTime >= duration)
				m_layerTime = (std::max)(0.0f, duration - 0.0001f);
		}
		m_layerElapsed += dt;
		if (m_layerStopping) m_layerStopElapsed += dt;
	}

	// 読み込み結果を反映する。
	if (m_currentAnim >= 0 && m_currentAnim < (int)m_spData->m_animations.size())
	{
		m_animTime = NormalizeAnimationTime(
			m_currentAnim,
			m_animTime + dt * m_animSpeed,
			m_animLoop);

		if (m_blendActive)
		{
			m_blendElapsed += dt;
			m_blendFromTime = NormalizeAnimationTime(
				m_blendFromAnim,
				m_blendFromTime + dt * m_blendFromSpeed,
				m_blendFromLoop);
		}

		EvaluateAnimation(m_animTime);

		if (m_blendActive && m_blendElapsed >= m_blendDuration)
		{
			m_blendActive = false;
			m_blendFromAnim = -1;
			m_blendElapsed = 0.0f;
			m_blendDuration = 0.0f;
		}
	}
	else
	{
		const auto& nodes = m_spData->m_nodes;
		for (size_t i = 0; i < nodes.size(); ++i)
		{
			m_nodeLocal[i] = nodes[i].localDefault;

			XMMATRIX M = XMLoadFloat4x4(&nodes[i].world);
			XMVECTOR s, q, t;
			if (XMMatrixDecompose(&s, &q, &t, M))
			{
				XMStoreFloat4(&m_nodeRotQ[i], q);
			}
			else
			{
				const auto& r = nodes[i].localDefault.rotation;
				XMVECTOR q2 = XMQuaternionRotationRollPitchYaw(r.x, r.y, r.z);
				XMStoreFloat4(&m_nodeRotQ[i], q2);
			}
		}
	}

	// 最後に攻撃などのOverlayをボーン単位で重ねる。
	ApplyAnimationLayer();
	if (m_layerTransitionActive &&
		(m_layerBlendInSeconds <= 0.0001f || m_layerElapsed >= m_layerBlendInSeconds))
	{
		m_layerTransitionActive = false;
		m_layerTransitionFromWeight = 0.0f;
		m_layerTransitionTransferMaskedParentRotation = false;
		m_layerTransitionTransferMaskedParentRotationWeight = 1.0f;
		m_layerTransitionRootBoneIndices.clear();
		m_layerTransitionBoneWeights.clear();
		m_layerTransitionPose.clear();
		m_layerTransitionRotQ.clear();
		m_layerTransitionCorrectedRotQ.clear();
	}

	// ノード情報を読み込む。[hsvZ
	CalcNodeMatrices();

	// 既定ポーズの world 行列を再計算する。
	const auto& nodes = m_spData->m_nodes;
	const auto& parts = m_spData->m_meshParts;

	for (size_t i = 0; i < parts.size(); ++i)
	{
		int nodeIndex = parts[i].nodeIndex;
		if (nodeIndex < 0 || nodeIndex >= (int)m_nodeWorld.size()) continue;
		m_meshWorlds[i] = m_nodeWorld[nodeIndex];
	}

	// スキンのローカル行列を更新する。
	if (m_spData->m_hasSkinned)
	{
		CalcSkinMatrices();
	}

	// Fade Outが完了したLayerはPose計算後に破棄する。
	const bool stopped = m_layerActive && m_layerStopping &&
		(m_layerBlendOutSeconds <= 0.0001f || m_layerStopElapsed >= m_layerBlendOutSeconds);
	const bool clipFinished = m_layerActive && !m_layerLoop && !m_layerHoldLastFrame && IsAnimationLayerFinished();
	if (stopped || clipFinished) ClearAnimationLayer();
}

void ModelWork::SetModelData(const std::shared_ptr<ModelData>& data)
{
	m_spData = data;
	if (!m_spData) return;

	const auto& nodes = m_spData->m_nodes;

	// ModelData のノード情報を ModelWork の実行時状態へコピーする。
	m_nodeLocal.resize(nodes.size());
	m_nodeWorld.resize(nodes.size());
	m_nodeRotQ.resize(nodes.size());          // 未使用の古いコメントを整理済み。

	for (size_t i = 0; i < nodes.size(); ++i)
	{
		m_nodeLocal[i] = nodes[i].localDefault;

		XMMATRIX M = XMLoadFloat4x4(&nodes[i].world);
		XMVECTOR s, q, t;
		if (XMMatrixDecompose(&s, &q, &t, M))
		{
			XMStoreFloat4(&m_nodeRotQ[i], q);
		}
		else
		{
			const auto& r = nodes[i].localDefault.rotation;
			XMVECTOR q2 = XMQuaternionRotationRollPitchYaw(r.x, r.y, r.z);
			XMStoreFloat4(&m_nodeRotQ[i], q2);
		}
	}

	// MeshPart ごとの meshWorlds を更新する。
	m_meshWorlds.clear();
	m_meshWorlds.resize(m_spData->m_meshParts.size());
	for (auto& mw : m_meshWorlds)
	{
		DirectX::XMStoreFloat4x4(&mw, DirectX::XMMatrixIdentity());
	}

	// スキン行列を最終バッファへ反映する。
	size_t jointCount = 0;
	for (auto& skin : m_spData->m_skins) jointCount += skin.joints.size();
	m_skinMatrices.resize(jointCount);
	for (auto& bm : m_skinMatrices)
	{
		DirectX::XMStoreFloat4x4(&bm, DirectX::XMMatrixIdentity());
	}

	DirectX::XMStoreFloat4x4(&m_rootWorld, DirectX::XMMatrixIdentity());
	m_currentAnim = -1;
	m_animTime = 0.0f;
	m_blendActive = false;
	m_blendFromAnim = -1;
	m_blendElapsed = 0.0f;
	m_blendDuration = 0.0f;
	m_blendPoseA.clear();
	m_blendPoseB.clear();
	m_blendRotA.clear();
	m_blendRotB.clear();
	ClearAnimationLayer();

	CalcNodeMatrices();
	{
		const auto& parts = m_spData->m_meshParts;
		for (size_t i = 0; i < parts.size() && i < m_meshWorlds.size(); ++i)
		{
			int nodeIndex = parts[i].nodeIndex;
			if (nodeIndex >= 0 && nodeIndex < (int)m_nodeWorld.size())
				m_meshWorlds[i] = m_nodeWorld[nodeIndex];
		}
	}
	if (m_spData->m_hasSkinned)
	{
		CalcSkinMatrices();
	}

}

int ModelWork::FindAnimation(const std::string& name) const
{
	if (!m_spData) return -1;

	const auto& anims = m_spData->m_animations;
	for (size_t i = 0; i < anims.size(); ++i)
	{
		if (anims[i].name == name) return (int)i;
	}
	return -1;
}

void ModelWork::PlayAnimation(int index, bool loop, float startTime)
{
	if (!m_spData)
	{
		m_currentAnim = -1;
		m_blendActive = false;
		return;
	}

	const auto& anims = m_spData->m_animations;
	if (index < 0 || index >= (int)anims.size())
	{
		m_currentAnim = -1;
		m_blendActive = false;
		return;
	}

	m_currentAnim = index;
	m_animLoop = loop;
	m_animTime = NormalizeAnimationTime(index, (std::max)(0.0f, startTime), loop);
	m_blendActive = false;
	m_blendFromAnim = -1;
	m_blendElapsed = 0.0f;
	m_blendDuration = 0.0f;
}

void ModelWork::PlayAnimationCrossFade(int index, bool loop, float startTime, float blendSeconds)
{
	if (!m_spData)
	{
		m_currentAnim = -1;
		m_blendActive = false;
		return;
	}

	const auto& anims = m_spData->m_animations;
	if (index < 0 || index >= (int)anims.size())
	{
		m_currentAnim = -1;
		m_blendActive = false;
		return;
	}

	const float safeBlend = ClampFloat(blendSeconds, 0.0f, 2.0f);
	const bool canBlendFromCurrent =
		safeBlend > 0.0001f &&
		m_currentAnim >= 0 &&
		m_currentAnim < static_cast<int>(anims.size()) &&
		!m_nodeLocal.empty() &&
		!m_nodeRotQ.empty();

	if (canBlendFromCurrent)
	{
		m_blendActive = true;
		m_blendFromAnim = m_currentAnim;
		m_blendFromTime = m_animTime;
		m_blendFromSpeed = m_animSpeed;
		m_blendFromLoop = m_animLoop;
		m_blendElapsed = 0.0f;
		m_blendDuration = safeBlend;
	}
	else
	{
		m_blendActive = false;
		m_blendFromAnim = -1;
		m_blendElapsed = 0.0f;
		m_blendDuration = 0.0f;
	}

	m_currentAnim = index;
	m_animLoop = loop;
	m_animTime = NormalizeAnimationTime(index, (std::max)(0.0f, startTime), loop);
}

void ModelWork::StopAnimation()
{
	m_currentAnim = -1;
	m_animTime = 0.0f;
	m_blendActive = false;
	m_blendFromAnim = -1;
	m_blendElapsed = 0.0f;
	m_blendDuration = 0.0f;
	ClearAnimationLayer();
}

void ModelWork::SetAnimationSpeed(float speed)
{
	m_animSpeed = ClampFloat(speed, 0.0f, 8.0f);
}

bool ModelWork::BuildAnimationLayerMask(const std::vector<std::string>& rootBoneNames, int featherDepth)
{
	if (!m_spData) return false;
	const auto& nodes = m_spData->m_nodes;
	m_layerBoneWeights.assign(nodes.size(), 0.0f);
	m_layerRootBoneIndices.clear();
	if (nodes.empty()) return false;

	if (rootBoneNames.empty())
	{
		std::fill(m_layerBoneWeights.begin(), m_layerBoneWeights.end(), 1.0f);
		return true;
	}

	auto lowerAscii = [](std::string_view value)
		{
			std::string out;
			out.reserve(value.size());
			for (unsigned char c : value) out.push_back(static_cast<char>(std::tolower(c)));
			return out;
		};
	auto findNode = [&](std::string_view name)
		{
			for (int i = 0; i < static_cast<int>(nodes.size()); ++i)
				if (nodes[static_cast<size_t>(i)].name == name) return i;
			const std::string lower = lowerAscii(name);
			for (int i = 0; i < static_cast<int>(nodes.size()); ++i)
				if (lowerAscii(nodes[static_cast<size_t>(i)].name) == lower) return i;
			return -1;
		};
	auto isSkeletonRoot = [&](int index)
		{
			if (index < 0 || index >= static_cast<int>(nodes.size())) return true;
			const std::string name = lowerAscii(nodes[static_cast<size_t>(index)].name);
			return name == "root" || name == "armature" || name == "scene" ||
				name.find("skeleton_root") != std::string::npos;
		};

	bool foundAny = false;
	const int feather = std::clamp(featherDepth, 0, 8);
	for (const std::string& rootName : rootBoneNames)
	{
		const int root = findNode(rootName);
		if (root < 0) continue;
		foundAny = true;
		if (std::find(m_layerRootBoneIndices.begin(), m_layerRootBoneIndices.end(), root) ==
			m_layerRootBoneIndices.end())
		{
			m_layerRootBoneIndices.push_back(root);
		}

		// 精密な構えでは、spine_01 -> handまでを途中で薄めると、
		// 親子の回転量が一致せず手先が本来の位置から外れる。
		// 選択ボーンとその子孫は必ず100%適用する。
		std::vector<int> stack{ root };
		while (!stack.empty())
		{
			const int index = stack.back();
			stack.pop_back();
			if (index < 0 || index >= static_cast<int>(nodes.size())) continue;
			m_layerBoneWeights[static_cast<size_t>(index)] = 1.0f;
			for (int child : nodes[static_cast<size_t>(index)].children)
				stack.push_back(child);
		}

		// 境界の急な折れだけを抑えるため、親方向へ少量だけ姿勢を逃がす。
		// root/Armatureまでは伝えず、脚や全身がADS姿勢へ引っ張られるのを防ぐ。
		int parent = nodes[static_cast<size_t>(root)].parent;
		for (int depth = 1; depth <= feather && parent >= 0; ++depth)
		{
			if (isSkeletonRoot(parent)) break;
			const float parentWeight = 0.25f * std::pow(0.5f, static_cast<float>(depth - 1));
			m_layerBoneWeights[static_cast<size_t>(parent)] =
				(std::max)(m_layerBoneWeights[static_cast<size_t>(parent)], parentWeight);
			parent = nodes[static_cast<size_t>(parent)].parent;
		}
	}
	return foundAny;
}

void ModelWork::BuildParentRotationTransferredPose(
	const std::vector<DirectX::XMFLOAT4>& sourceRotations,
	const std::vector<int>& rootBoneIndices, float transferWeight,
	std::vector<DirectX::XMFLOAT4>& outRotations) const
{
	outRotations = sourceRotations;
	if (!m_spData || rootBoneIndices.empty() || sourceRotations.empty()) return;
	const float weight = ClampFloat(std::isfinite(transferWeight) ? transferWeight : 1.0f, 0.0f, 1.0f);
	if (weight <= 0.00001f) return;

	const auto& nodes = m_spData->m_nodes;
	for (const int rootIndex : rootBoneIndices)
	{
		if (rootIndex < 0 || rootIndex >= static_cast<int>(nodes.size()) ||
			rootIndex >= static_cast<int>(sourceRotations.size()) ||
			rootIndex >= static_cast<int>(m_nodeRotQ.size()))
		{
			continue;
		}

		std::vector<int> parentChain;
		for (int parent = nodes[static_cast<size_t>(rootIndex)].parent;
			parent >= 0 && parent < static_cast<int>(nodes.size());
			parent = nodes[static_cast<size_t>(parent)].parent)
		{
			parentChain.push_back(parent);
		}

		DirectX::XMMATRIX baseParentWorld = DirectX::XMMatrixIdentity();
		DirectX::XMMATRIX layerParentWorld = DirectX::XMMatrixIdentity();
		for (auto it = parentChain.rbegin(); it != parentChain.rend(); ++it)
		{
			const int index = *it;
			const DirectX::XMVECTOR baseQ = index < static_cast<int>(m_nodeRotQ.size())
				? DirectX::XMLoadFloat4(&m_nodeRotQ[static_cast<size_t>(index)])
				: DirectX::XMQuaternionIdentity();
			const DirectX::XMVECTOR layerQ = index < static_cast<int>(sourceRotations.size())
				? DirectX::XMLoadFloat4(&sourceRotations[static_cast<size_t>(index)])
				: baseQ;
			baseParentWorld = DirectX::XMMatrixRotationQuaternion(baseQ) * baseParentWorld;
			layerParentWorld = DirectX::XMMatrixRotationQuaternion(layerQ) * layerParentWorld;
		}

		const DirectX::XMVECTOR originalRootQ =
			DirectX::XMLoadFloat4(&sourceRotations[static_cast<size_t>(rootIndex)]);
		const DirectX::XMMATRIX desiredRootWorld =
			DirectX::XMMatrixRotationQuaternion(originalRootQ) * layerParentWorld;
		DirectX::XMVECTOR determinant = DirectX::XMVectorZero();
		const DirectX::XMMATRIX inverseBaseParent =
			DirectX::XMMatrixInverse(&determinant, baseParentWorld);
		const DirectX::XMMATRIX correctedRootLocal = desiredRootWorld * inverseBaseParent;
		DirectX::XMVECTOR correctedQ =
			DirectX::XMQuaternionNormalize(DirectX::XMQuaternionRotationMatrix(correctedRootLocal));
		correctedQ = DirectX::XMQuaternionSlerp(originalRootQ, correctedQ, weight);
		correctedQ = DirectX::XMQuaternionNormalize(correctedQ);
		DirectX::XMStoreFloat4(&outRotations[static_cast<size_t>(rootIndex)], correctedQ);
	}
}

bool ModelWork::PlayAnimationLayer(const AnimationLayerDesc& desc)
{
	if (!m_spData) return false;
	if (desc.animationIndex < 0 || desc.animationIndex >= static_cast<int>(m_spData->m_animations.size())) return false;

	// 新しいMaskを先に一時作成し、失敗時に現在のLayerを壊さない。
	const std::vector<float> previousMask = m_layerBoneWeights;
	const std::vector<int> previousRootBoneIndices = m_layerRootBoneIndices;
	if (!BuildAnimationLayerMask(desc.rootBoneNames, desc.maskFeatherDepth))
	{
		m_layerBoneWeights = previousMask;
		m_layerRootBoneIndices = previousRootBoneIndices;
		return false;
	}
	const std::vector<float> nextMask = m_layerBoneWeights;
	const std::vector<int> nextRootBoneIndices = m_layerRootBoneIndices;

	// 構えLayerから射撃Layerなどへ切り替える場合、現在のOverlay姿勢を保存する。
	// 基礎Idle/Walkへ一度戻してから新しいLayerを足すのではなく、Overlay同士を直接補間する。
	m_layerTransitionActive = false;
	m_layerTransitionFromWeight = 0.0f;
	m_layerTransitionTransferMaskedParentRotation = false;
	m_layerTransitionTransferMaskedParentRotationWeight = 1.0f;
	m_layerTransitionBoneWeights.clear();
	m_layerTransitionRootBoneIndices.clear();
	m_layerTransitionPose.clear();
	m_layerTransitionRotQ.clear();
	m_layerTransitionCorrectedRotQ.clear();
	if (m_layerActive && m_layerAnimationIndex >= 0 &&
		m_layerAnimationIndex < static_cast<int>(m_spData->m_animations.size()) &&
		desc.blendInSeconds > 0.0001f)
	{
		EvaluateAnimationClipPose(m_layerAnimationIndex, m_layerTime, m_layerLoop,
			m_layerTransitionPose, m_layerTransitionRotQ);
		m_layerTransitionBoneWeights = previousMask;
		m_layerTransitionRootBoneIndices = previousRootBoneIndices;
		m_layerTransitionFromWeight = ClampFloat(
			m_layerCurrentWeight > 0.0001f ? m_layerCurrentWeight : m_layerTargetWeight, 0.0f, 1.0f);
		m_layerTransitionBlendTranslation = m_layerBlendTranslation;
		m_layerTransitionBlendRotation = m_layerBlendRotation;
		m_layerTransitionBlendScale = m_layerBlendScale;
		m_layerTransitionTransferMaskedParentRotation = m_layerTransferMaskedParentRotation;
		m_layerTransitionTransferMaskedParentRotationWeight = m_layerTransferMaskedParentRotationWeight;
		m_layerTransitionActive = !m_layerTransitionPose.empty();
	}

	m_layerBoneWeights = nextMask;
	m_layerRootBoneIndices = nextRootBoneIndices;
	m_layerActive = true;
	m_layerStopping = false;
	m_layerAnimationIndex = desc.animationIndex;
	m_layerLoop = desc.loop;
	m_layerHoldLastFrame = desc.holdLastFrame && !desc.loop;
	m_layerTime = NormalizeAnimationTime(desc.animationIndex, (std::max)(0.0f, desc.startTime), desc.loop);
	m_layerSpeed = ClampFloat(std::isfinite(desc.speed) ? desc.speed : 1.0f, 0.0f, 8.0f);
	m_layerTargetWeight = ClampFloat(std::isfinite(desc.weight) ? desc.weight : 1.0f, 0.0f, 1.0f);
	m_layerCurrentWeight = (desc.blendInSeconds <= 0.0001f || m_layerTransitionActive)
		? m_layerTargetWeight : 0.0f;
	m_layerElapsed = 0.0f;
	m_layerStopElapsed = 0.0f;
	m_layerBlendInSeconds = ClampFloat(std::isfinite(desc.blendInSeconds) ? desc.blendInSeconds : 0.08f, 0.0f, 2.0f);
	m_layerBlendOutSeconds = ClampFloat(std::isfinite(desc.blendOutSeconds) ? desc.blendOutSeconds : 0.15f, 0.0f, 2.0f);
	m_layerBlendTranslation = desc.blendTranslation;
	m_layerBlendRotation = desc.blendRotation;
	m_layerBlendScale = desc.blendScale;
	m_layerTransferMaskedParentRotation = desc.transferMaskedParentRotation;
	m_layerTransferMaskedParentRotationWeight = ClampFloat(
		std::isfinite(desc.transferMaskedParentRotationWeight)
		? desc.transferMaskedParentRotationWeight : 1.0f, 0.0f, 1.0f);
	return true;
}

void ModelWork::SetAnimationLayerRootPitchOffset(float pitchRadians, float weight)
{
	const float safePitch = std::isfinite(pitchRadians) ? pitchRadians : 0.0f;
	m_layerRootPitchOffsetRadians = ClampFloat(safePitch, -DirectX::XM_PIDIV2, DirectX::XM_PIDIV2);
	m_layerRootPitchOffsetWeight = ClampFloat(
		std::isfinite(weight) ? weight : 1.0f, 0.0f, 1.0f);
}

void ModelWork::StopAnimationLayer(float blendOutSeconds)
{
	if (!m_layerActive) return;
	if (std::isfinite(blendOutSeconds) && blendOutSeconds >= 0.0f)
		m_layerBlendOutSeconds = ClampFloat(blendOutSeconds, 0.0f, 2.0f);
	m_layerStopping = true;
	m_layerStopElapsed = 0.0f;
	// 切り替え途中でも旧/新OverlayをまとめてFade Outし、姿勢の跳ねを作らない。
	if (m_layerBlendOutSeconds <= 0.0001f) ClearAnimationLayer();
}

bool ModelWork::IsAnimationLayerFinished() const
{
	if (!m_layerActive || !m_spData) return true;
	if (m_layerLoop) return false;
	if (m_layerAnimationIndex < 0 || m_layerAnimationIndex >= static_cast<int>(m_spData->m_animations.size())) return true;
	const float duration = m_spData->m_animations[static_cast<size_t>(m_layerAnimationIndex)].duration;
	return duration <= 0.0f || m_layerTime >= duration - 0.0001f;
}

void ModelWork::ClearAnimationLayer()
{
	m_layerActive = false;
	m_layerStopping = false;
	m_layerAnimationIndex = -1;
	m_layerTime = 0.0f;
	m_layerSpeed = 1.0f;
	m_layerTargetWeight = 1.0f;
	m_layerCurrentWeight = 0.0f;
	m_layerElapsed = 0.0f;
	m_layerStopElapsed = 0.0f;
	m_layerBlendInSeconds = 0.08f;
	m_layerBlendOutSeconds = 0.15f;
	m_layerLoop = false;
	m_layerHoldLastFrame = false;
	m_layerBlendTranslation = false;
	m_layerBlendRotation = true;
	m_layerBlendScale = false;
	m_layerTransferMaskedParentRotation = false;
	m_layerTransferMaskedParentRotationWeight = 1.0f;
	m_layerRootBoneIndices.clear();
	m_layerBoneWeights.clear();
	m_layerPose.clear();
	m_layerRotQ.clear();
	m_layerCorrectedRotQ.clear();
	m_layerTransitionActive = false;
	m_layerTransitionFromWeight = 0.0f;
	m_layerTransitionBlendTranslation = false;
	m_layerTransitionBlendRotation = true;
	m_layerTransitionBlendScale = false;
	m_layerTransitionTransferMaskedParentRotation = false;
	m_layerTransitionTransferMaskedParentRotationWeight = 1.0f;
	m_layerTransitionRootBoneIndices.clear();
	m_layerTransitionBoneWeights.clear();
	m_layerTransitionPose.clear();
	m_layerTransitionRotQ.clear();
	m_layerTransitionCorrectedRotQ.clear();
}

void ModelWork::SetRootTransform(const XMFLOAT4X4& world)
{
	m_rootWorld = world;
}

float ModelWork::NormalizeAnimationTime(int clipIndex, float timeSec, bool loop) const
{
	if (!m_spData) return (std::max)(0.0f, timeSec);
	const auto& anims = m_spData->m_animations;
	if (clipIndex < 0 || clipIndex >= static_cast<int>(anims.size())) return (std::max)(0.0f, timeSec);

	const float duration = anims[static_cast<size_t>(clipIndex)].duration;
	if (duration <= 0.0f) return (std::max)(0.0f, timeSec);

	if (loop)
	{
		float t = fmodf(timeSec, duration);
		if (t < 0.0f) t += duration;
		return t;
	}

	return ClampFloat(timeSec, 0.0f, duration);
}

void ModelWork::EvaluateAnimationClipPose(int clipIndex, float timeSec, bool loop,
	std::vector<Transform>& outLocal,
	std::vector<XMFLOAT4>& outRotQ) const
{
	if (!m_spData) return;

	const auto& anims = m_spData->m_animations;
	const auto& nodesData = m_spData->m_nodes;
	if (clipIndex < 0 || clipIndex >= static_cast<int>(anims.size())) return;

	outLocal.resize(nodesData.size());
	outRotQ.resize(nodesData.size());

	for (size_t i = 0; i < nodesData.size(); ++i)
	{
		outLocal[i] = nodesData[i].localDefault;

		XMMATRIX M = XMLoadFloat4x4(&nodesData[i].world);
		XMVECTOR s, q, t;
		if (XMMatrixDecompose(&s, &q, &t, M))
		{
			XMStoreFloat4(&outRotQ[i], q);
		}
		else
		{
			const auto& r = nodesData[i].localDefault.rotation;
			XMVECTOR q0 = XMQuaternionRotationRollPitchYaw(r.x, r.y, r.z);
			XMStoreFloat4(&outRotQ[i], q0);
		}
	}

	const auto& clip = anims[static_cast<size_t>(clipIndex)];
	const float tSec = NormalizeAnimationTime(clipIndex, timeSec, loop);

	auto sample = [](const std::vector<float>& times,
		const auto& values,
		float t,
		auto lerpFunc)
		{
			using V = typename std::remove_reference<decltype(values[0])>::type;

			if (times.empty())  return V{};
			if (t <= times.front()) return values.front();
			if (t >= times.back())  return values.back();

			size_t lo = 0, hi = times.size() - 1;
			while (hi - lo > 1)
			{
				size_t mid = (lo + hi) / 2;
				if (times[mid] <= t) lo = mid; else hi = mid;
			}
			float u = (t - times[lo]) / (times[hi] - times[lo]);
			return lerpFunc(values[lo], values[hi], u);
		};

	auto lerp3 = [](const XMFLOAT3& a, const XMFLOAT3& b, float u)
		{
			return XMFLOAT3(
				a.x + (b.x - a.x) * u,
				a.y + (b.y - a.y) * u,
				a.z + (b.z - a.z) * u);
		};

	auto slerp4 = [](const XMFLOAT4& a, const XMFLOAT4& b, float u)
		{
			XMVECTOR qa = XMVectorSet(a.x, a.y, a.z, a.w);
			XMVECTOR qb = XMVectorSet(b.x, b.y, b.z, b.w);
			XMVECTOR q = XMQuaternionSlerp(qa, qb, u);
			XMFLOAT4 out; XMStoreFloat4(&out, q);
			return out;
		};

	for (const auto& kv : clip.tracks)
	{
		int nodeIndex = kv.first;
		const auto& tr = kv.second;
		if (nodeIndex < 0 || nodeIndex >= static_cast<int>(outLocal.size())) continue;

		if (!tr.timesT.empty())
		{
			auto v = sample(tr.timesT, tr.valuesT, tSec, lerp3);
			outLocal[static_cast<size_t>(nodeIndex)].position = v;
		}

		if (!tr.timesS.empty())
		{
			auto v = sample(tr.timesS, tr.valuesS, tSec, lerp3);
			outLocal[static_cast<size_t>(nodeIndex)].scale = v;
		}

		if (!tr.timesR.empty())
		{
			auto v = sample(tr.timesR, tr.valuesR, tSec, slerp4);
			outRotQ[static_cast<size_t>(nodeIndex)] = v;
		}
	}
}

void ModelWork::EvaluateAnimation(float timeSec)
{
	if (!m_spData) return;

	const auto& anims = m_spData->m_animations;
	if (m_currentAnim < 0 || m_currentAnim >= (int)anims.size()) return;

	EvaluateAnimationClipPose(m_currentAnim, timeSec, m_animLoop, m_blendPoseB, m_blendRotB);

	if (!m_blendActive ||
		m_blendFromAnim < 0 ||
		m_blendFromAnim >= static_cast<int>(anims.size()) ||
		m_blendDuration <= 0.0001f)
	{
		m_nodeLocal = m_blendPoseB;
		m_nodeRotQ = m_blendRotB;
		return;
	}

	EvaluateAnimationClipPose(m_blendFromAnim, m_blendFromTime, m_blendFromLoop, m_blendPoseA, m_blendRotA);

	const size_t nodeCount = m_spData->m_nodes.size();
	m_nodeLocal.resize(nodeCount);
	m_nodeRotQ.resize(nodeCount);

	float u = ClampFloat(m_blendElapsed / m_blendDuration, 0.0f, 1.0f);
	// SmoothStep。線形よりつなぎ目が目立ちにくく、補間終了時に速度が落ち着く。
	u = u * u * (3.0f - 2.0f * u);

	for (size_t i = 0; i < nodeCount; ++i)
	{
		const Transform& a = (i < m_blendPoseA.size()) ? m_blendPoseA[i] : m_spData->m_nodes[i].localDefault;
		const Transform& b = (i < m_blendPoseB.size()) ? m_blendPoseB[i] : m_spData->m_nodes[i].localDefault;

		Transform out = b;
		out.position = Math::Vector3(
			a.position.x + (b.position.x - a.position.x) * u,
			a.position.y + (b.position.y - a.position.y) * u,
			a.position.z + (b.position.z - a.position.z) * u);
		out.scale = Math::Vector3(
			a.scale.x + (b.scale.x - a.scale.x) * u,
			a.scale.y + (b.scale.y - a.scale.y) * u,
			a.scale.z + (b.scale.z - a.scale.z) * u);
		out.matrixMode = false;
		out.dirty = true;
		m_nodeLocal[i] = out;

		XMFLOAT4 qa = (i < m_blendRotA.size()) ? m_blendRotA[i] : XMFLOAT4(0, 0, 0, 1);
		XMFLOAT4 qb = (i < m_blendRotB.size()) ? m_blendRotB[i] : XMFLOAT4(0, 0, 0, 1);
		XMVECTOR vqa = XMVectorSet(qa.x, qa.y, qa.z, qa.w);
		XMVECTOR vqb = XMVectorSet(qb.x, qb.y, qb.z, qb.w);
		XMVECTOR q = XMQuaternionSlerp(vqa, vqb, u);
		XMStoreFloat4(&m_nodeRotQ[i], q);
	}
}

namespace
{
	float SmoothStep01(float value)
	{
		value = ClampFloat(value, 0.0f, 1.0f);
		return value * value * (3.0f - 2.0f * value);
	}
}

void ModelWork::ApplyAnimationLayer()
{
	if (!m_layerActive || !m_spData) return;
	const auto& animations = m_spData->m_animations;
	if (m_layerAnimationIndex < 0 || m_layerAnimationIndex >= static_cast<int>(animations.size()))
	{
		ClearAnimationLayer();
		return;
	}

	EvaluateAnimationClipPose(m_layerAnimationIndex, m_layerTime, m_layerLoop, m_layerPose, m_layerRotQ);

	const std::vector<DirectX::XMFLOAT4>* activeLayerRotations = &m_layerRotQ;
	if (m_layerTransferMaskedParentRotation && !m_layerRootBoneIndices.empty())
	{
		BuildParentRotationTransferredPose(m_layerRotQ, m_layerRootBoneIndices,
			m_layerTransferMaskedParentRotationWeight, m_layerCorrectedRotQ);
		activeLayerRotations = &m_layerCorrectedRotQ;
	}

	const std::vector<DirectX::XMFLOAT4>* transitionLayerRotations = &m_layerTransitionRotQ;
	if (m_layerTransitionActive && m_layerTransitionTransferMaskedParentRotation &&
		!m_layerTransitionRootBoneIndices.empty())
	{
		BuildParentRotationTransferredPose(m_layerTransitionRotQ, m_layerTransitionRootBoneIndices,
			m_layerTransitionTransferMaskedParentRotationWeight, m_layerTransitionCorrectedRotQ);
		transitionLayerRotations = &m_layerTransitionCorrectedRotQ;
	}

	// 停止中は Blend Out、ループしない Clip は終わりに向けて自然に抜く。
	float fadeOut = 1.0f;
	if (m_layerStopping)
	{
		fadeOut = m_layerBlendOutSeconds > 0.0001f
			? 1.0f - SmoothStep01(m_layerStopElapsed / m_layerBlendOutSeconds) : 0.0f;
	}
	else if (!m_layerLoop && !m_layerHoldLastFrame)
	{
		const float duration = animations[static_cast<size_t>(m_layerAnimationIndex)].duration;
		if (duration > 0.0f && m_layerBlendOutSeconds > 0.0001f)
		{
			const float remaining = (std::max)(0.0f, duration - m_layerTime);
			fadeOut = SmoothStep01(remaining / m_layerBlendOutSeconds);
		}
	}

	// 切替中は Blend In の進み具合が旧→新の比率になり、通常時は単純な Fade In になる。
	const float blendIn = m_layerBlendInSeconds > 0.0001f ? SmoothStep01(m_layerElapsed / m_layerBlendInSeconds) : 1.0f;
	const float transitionAlpha = m_layerTransitionActive ? blendIn : 1.0f;
	const float fadeIn = m_layerTransitionActive ? 1.0f : blendIn;
	m_layerCurrentWeight = m_layerTransitionActive
		? ClampFloat((m_layerTransitionFromWeight * (1.0f - transitionAlpha) +
			m_layerTargetWeight * transitionAlpha) * fadeOut, 0.0f, 1.0f)
		: ClampFloat(m_layerTargetWeight * fadeIn * fadeOut, 0.0f, 1.0f);

	const size_t nodeCount = m_spData->m_nodes.size();
	if (m_nodeLocal.size() < nodeCount) m_nodeLocal.resize(nodeCount);
	if (m_nodeRotQ.size() < nodeCount) m_nodeRotQ.resize(nodeCount, XMFLOAT4(0, 0, 0, 1));

	if (m_layerTransitionActive)
	{
		// 旧Overlayを徐々に抜きながら、新Overlayを同時に入れる。
		// 手・肩が一瞬だけIdle/Walkへ戻る中間フレームを作らない。
		BlendLayerPoseIntoNodes(m_layerTransitionPose, *transitionLayerRotations, m_layerTransitionBoneWeights,
			m_layerTransitionFromWeight * (1.0f - transitionAlpha) * fadeOut,
			m_layerTransitionBlendTranslation, m_layerTransitionBlendRotation, m_layerTransitionBlendScale);
		BlendLayerPoseIntoNodes(m_layerPose, *activeLayerRotations, m_layerBoneWeights,
			m_layerTargetWeight * transitionAlpha * fadeOut,
			m_layerBlendTranslation, m_layerBlendRotation, m_layerBlendScale);
	}
	else
	{
		BlendLayerPoseIntoNodes(m_layerPose, *activeLayerRotations, m_layerBoneWeights, m_layerCurrentWeight,
			m_layerBlendTranslation, m_layerBlendRotation, m_layerBlendScale);
	}

	ApplyLayerRootPitchOffset();
}

// Overlay の姿勢をボーンごとの Mask 重み × globalWeight で現在の姿勢へ混ぜる。
void ModelWork::BlendLayerPoseIntoNodes(const std::vector<Transform>& pose, const std::vector<XMFLOAT4>& rotations,
	const std::vector<float>& maskWeights, float globalWeight, bool blendTranslation, bool blendRotation, bool blendScale)
{
	if (globalWeight <= 0.00001f) return;
	const size_t nodeCount = m_spData->m_nodes.size();
	for (size_t i = 0; i < nodeCount; ++i)
	{
		const float mask = i < maskWeights.size() ? maskWeights[i] : 0.0f;
		const float weight = ClampFloat(mask * globalWeight, 0.0f, 1.0f);
		if (weight <= 0.00001f) continue;

		if (i < pose.size())
		{
			const Transform& layer = pose[i];
			Transform& base = m_nodeLocal[i];
			if (blendTranslation)
			{
				base.position = Math::Vector3(
					base.position.x + (layer.position.x - base.position.x) * weight,
					base.position.y + (layer.position.y - base.position.y) * weight,
					base.position.z + (layer.position.z - base.position.z) * weight);
			}
			if (blendScale)
			{
				base.scale = Math::Vector3(
					base.scale.x + (layer.scale.x - base.scale.x) * weight,
					base.scale.y + (layer.scale.y - base.scale.y) * weight,
					base.scale.z + (layer.scale.z - base.scale.z) * weight);
			}
			base.matrixMode = false;
			base.dirty = true;
		}

		if (blendRotation && i < rotations.size())
		{
			const XMVECTOR resultQ = XMQuaternionSlerp(XMLoadFloat4(&m_nodeRotQ[i]), XMLoadFloat4(&rotations[i]), weight);
			XMStoreFloat4(&m_nodeRotQ[i], resultQ);
		}
	}
}

// カメラのPitchをPlayer Entity全体へ入れるとCapsuleや接地まで傾くため、
// Overlayの開始ボーン（通常spine_01）へだけ追加する。
//
// 注意: FBX由来の骨ではspine_01のLocal X軸がキャラクターの右方向とは限らない。
// このモデルではLocal Xがほぼ上方向を向いているため、単純なRotationXをLocalへ
// 掛けるとPitchではなくYaw（左右旋回）になっていた。ここではキャラクターの
// Model空間X軸を親ボーン空間へ変換し、その軸で回転させる。
void ModelWork::ApplyLayerRootPitchOffset()
{
	const float proceduralPitch = m_layerRootPitchOffsetRadians * m_layerRootPitchOffsetWeight;
	if (std::fabs(proceduralPitch) <= 0.000001f || m_layerRootBoneIndices.empty()) return;

	const auto& nodes = m_spData->m_nodes;
	const int nodeCount = static_cast<int>(nodes.size());
	const int rotationCount = static_cast<int>(m_nodeRotQ.size());
	const XMVECTOR modelRightAxis = XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
	for (const int rootIndex : m_layerRootBoneIndices)
	{
		if (rootIndex < 0 || rootIndex >= rotationCount || rootIndex >= nodeCount) continue;

		// Rootボーンの親からSkeleton Rootまでの回転をModel空間で組み立てる。
		// CalcNodeMatricesと同じく、row-vector規約の local * parent 順。
		XMMATRIX parentModelRotation = XMMatrixIdentity();
		int ancestor = nodes[static_cast<size_t>(rootIndex)].parent;
		int guard = 0;
		while (ancestor >= 0 && ancestor < nodeCount && guard++ < nodeCount)
		{
			if (ancestor < rotationCount)
			{
				const XMVECTOR ancestorQ = XMQuaternionNormalize(XMLoadFloat4(&m_nodeRotQ[static_cast<size_t>(ancestor)]));
				parentModelRotation = parentModelRotation * XMMatrixRotationQuaternion(ancestorQ);
			}
			ancestor = nodes[static_cast<size_t>(ancestor)].parent;
		}

		// Model空間の右軸を、RootボーンがLocal回転を記述する親空間へ戻す。
		// 回転行列だけで構成しているため、逆行列はTransposeでよい。
		XMVECTOR pitchAxisInParent = XMVector3TransformNormal(modelRightAxis, XMMatrixTranspose(parentModelRotation));
		const float axisLengthSq = XMVectorGetX(XMVector3LengthSq(pitchAxisInParent));
		if (!std::isfinite(axisLengthSq) || axisLengthSq <= 1.0e-8f) continue;
		pitchAxisInParent = XMVector3Normalize(pitchAxisInParent);

		// Bone Local -> Parent の後にParent空間Pitchを加える。
		// これにより骨のLocal軸が特殊でも、見た目は必ず上下へ追従する。
		const XMVECTOR currentQ = XMQuaternionNormalize(XMLoadFloat4(&m_nodeRotQ[static_cast<size_t>(rootIndex)]));
		const XMMATRIX resultRotation = XMMatrixRotationQuaternion(currentQ) * XMMatrixRotationAxis(pitchAxisInParent, proceduralPitch);
		XMStoreFloat4(&m_nodeRotQ[static_cast<size_t>(rootIndex)], XMQuaternionNormalize(XMQuaternionRotationMatrix(resultRotation)));
	}
}

void ModelWork::CalcNodeMatrices()
{
	using namespace DirectX;
	//
	XMMATRIX root = XMLoadFloat4x4(&m_rootWorld);
	const auto& nodes = m_spData->m_nodes;

	std::vector<uint8_t> done(nodes.size(), 0);
	std::function<void(size_t)> eval = [&](size_t i)
		{
			if (i >= nodes.size()) return;
			if (done[i]) return;

			int parent = nodes[i].parent;
			XMMATRIX parentW = root;
			if (parent >= 0 && parent < (int)nodes.size())
			{
				eval((size_t)parent);
				parentW = XMLoadFloat4x4(&m_nodeWorld[parent]);
			}

			const auto& t = m_nodeLocal[i];
			XMMATRIX S = XMMatrixScaling(t.scale.x, t.scale.y, t.scale.z);
			XMMATRIX R = XMMatrixIdentity();
			if (i < m_nodeRotQ.size())
			{
				XMVECTOR q = XMLoadFloat4(&m_nodeRotQ[i]);
				R = XMMatrixRotationQuaternion(q);
			}
			XMMATRIX T = XMMatrixTranslation(t.position.x, t.position.y, t.position.z);
			XMMATRIX local = S * R * T;
			XMMATRIX world = local * parentW;
			XMStoreFloat4x4(&m_nodeWorld[i], world);
			done[i] = 1;
		};

	for (size_t i = 0; i < nodes.size(); ++i)
		eval(i);
}

void ModelWork::CalcSkinMatrices()
{
	if (!m_spData) return;

	const auto& skins = m_spData->m_skins;
	const auto& parts = m_spData->m_meshParts;

	size_t dstOffset = 0;

	for (size_t skinIndex = 0; skinIndex < skins.size(); ++skinIndex)
	{
		const auto& skin = skins[skinIndex];
		const size_t jointCount = skin.joints.size();
		if (dstOffset + jointCount > m_skinMatrices.size())
		{
			m_skinMatrices.resize(dstOffset + jointCount);
		}

		// glTF の skin matrix は mesh node 空間 -> skeleton/joint 空間への変換。
		// 描画側では skin 後に meshWorld を object world として掛けるため、
		// mesh node の world をここで一度打ち消す必要がある。
		// これにより Armature/Bip001 などに scale=0.01 が入ったFBX由来モデルでも、
		// スケールが二重に効かず、既存の通常モデルでは meshWorld が Identity なら従来通りになる。
		XMMATRIX meshWorld = XMMatrixIdentity();
		for (const auto& part : parts)
		{
			if (!part.skinned) continue;
			if (part.skinIndex != static_cast<int>(skinIndex)) continue;
			if (part.nodeIndex < 0 || part.nodeIndex >= static_cast<int>(m_nodeWorld.size())) continue;

			meshWorld = XMLoadFloat4x4(&m_nodeWorld[static_cast<size_t>(part.nodeIndex)]);
			break;
		}

		XMVECTOR det = XMVectorZero();
		const XMMATRIX inverseMeshWorld = XMMatrixInverse(&det, meshWorld);

		for (size_t j = 0; j < jointCount; ++j)
		{
			const auto& joint = skin.joints[j];

			XMMATRIX jointWorld =
				(joint.nodeIndex >= 0 && joint.nodeIndex < (int)m_nodeWorld.size())
				? XMLoadFloat4x4(&m_nodeWorld[static_cast<size_t>(joint.nodeIndex)])
				: XMMatrixIdentity();

			XMMATRIX invBind = XMLoadFloat4x4(&joint.inverseBind);

			XMMATRIX finalM = invBind * jointWorld * inverseMeshWorld;

			XMStoreFloat4x4(&m_skinMatrices[dstOffset + j], finalM);
		}

		dstOffset += jointCount;
	}
}
