#pragma once

#include <DirectXMath.h>
#include <SimpleMath.h>
#include <algorithm>
#include <cmath>

#ifndef ENGINECORE_SIMPLEMATH_ALIAS_DEFINED
#define ENGINECORE_SIMPLEMATH_ALIAS_DEFINED
namespace Math = DirectX::SimpleMath;
#endif

// TRS(互換) + Matrix(本命) のトランスフォーム。
// - 以前: position/rotation/scale だけで親子関係が作れない
// - 今回: local/world Matrix をキャッシュして、親子関係も扱える
//
// 注意:
// - position/rotation/scale は「ローカル」値。
// - GetMatrix() は「ワールド」行列 (local * parentWorld)
// - SetLocalMatrix / SetWorldMatrix で “行列で管理” に切り替えられる
struct Transform
{
	// ---- 旧形式のローカルTRS ----
	Math::Vector3 position{ 0.0f, 0.0f, 0.0f };
	Math::Vector3 rotation{ 0.0f, 0.0f, 0.0f }; // x=pitch, y=yaw, z=roll（ラジアン）
	Math::Vector3 scale{ 1.0f, 1.0f, 1.0f };

	// ---- 親子関係 ----
	Transform* parent = nullptr;

	// ---- 行列モード（local/world） ----
	mutable DirectX::SimpleMath::Matrix localMatrix = DirectX::SimpleMath::Matrix::Identity;
	mutable DirectX::SimpleMath::Matrix worldMatrix = DirectX::SimpleMath::Matrix::Identity;

	// true: localMatrix が正。false: TRS が正。
	bool matrixMode = false;

	// matrixMode 中でも、既存 System が public TRS を直接書き換えた場合は
	// その変更を検出して従来の TRS モードへ戻す。
	// これにより親子変更時は正確な localMatrix を保持しつつ、既存コードとの互換性も維持する。
	mutable Math::Vector3 matrixModePositionSnapshot{ 0.0f, 0.0f, 0.0f };
	mutable Math::Vector3 matrixModeRotationSnapshot{ 0.0f, 0.0f, 0.0f };
	mutable Math::Vector3 matrixModeScaleSnapshot{ 1.0f, 1.0f, 1.0f };
	mutable bool hasMatrixModeTRSSnapshot = false;

	// 外部コード（sys など）が「今フレームに Transform を書き換えたか」を知るためのフラグ。
	// UpdateCache() 内部では早期終了に使わない（TRS モードは毎回組み立て直す）。
	// 読み取り後は呼び出し側が false に戻す責務を持つ。
	mutable bool dirty = true;

	// 親を設定（ワールド更新が必要になる）
	void SetParent(Transform* p)
	{
		parent = p;
		dirty = true;
	}

	void MarkDirty() { dirty = true; }

	static float StabilizeLinearValue(float value)
	{
		if (!std::isfinite(value)) return 0.0f;
		if (std::fabs(value) < 1.0e-6f) return 0.0f;

		// Matrix::Decompose 由来の 0.99999988 / 3.30000019 のような誤差だけを除去する。
		// 大きく異なる値を勝手に丸めないよう、非常に近い場合だけスナップする。
		const float tolerance = std::max(1.0e-6f, std::fabs(value) * 2.0e-7f);
		constexpr float steps[] = { 1.0f, 0.5f, 0.25f, 0.1f, 0.01f, 0.001f };
		for (const float step : steps)
		{
			const float snapped = std::round(value / step) * step;
			if (std::fabs(value - snapped) <= tolerance)
			{
				return (std::fabs(snapped) < 1.0e-6f) ? 0.0f : snapped;
			}
		}
		return value;
	}

	static Math::Vector3 StabilizeLinearVector(const Math::Vector3& value)
	{
		return {
			StabilizeLinearValue(value.x),
			StabilizeLinearValue(value.y),
			StabilizeLinearValue(value.z)
		};
	}

	static float WrapRadiansNear(float radians, float referenceRadians)
	{
		if (!std::isfinite(radians)) return 0.0f;
		if (!std::isfinite(referenceRadians)) return radians;

		float delta = std::fmod(radians - referenceRadians, DirectX::XM_2PI);
		if (delta > DirectX::XM_PI) delta -= DirectX::XM_2PI;
		if (delta < -DirectX::XM_PI) delta += DirectX::XM_2PI;
		return referenceRadians + delta;
	}

	static float StabilizeRotationRadians(float radians, float referenceRadians)
	{
		radians = WrapRadiansNear(radians, referenceRadians);
		if (!std::isfinite(radians)) return 0.0f;

		// Inspector は 0.01 度表示なので、0.001 度以内の Decompose 誤差だけを戻す。
		const float degrees = DirectX::XMConvertToDegrees(radians);
		const float snappedDegrees = std::round(degrees * 100.0f) / 100.0f;
		if (std::fabs(degrees - snappedDegrees) <= 0.001f)
		{
			radians = DirectX::XMConvertToRadians(snappedDegrees);
		}

		return (std::fabs(radians) < 1.0e-7f) ? 0.0f : radians;
	}

	static Math::Vector3 StabilizeRotationVector(const Math::Vector3& value, const Math::Vector3& reference)
	{
		return {
			StabilizeRotationRadians(value.x, reference.x),
			StabilizeRotationRadians(value.y, reference.y),
			StabilizeRotationRadians(value.z, reference.z)
		};
	}

	static double StableLinearJsonNumber(float value)
	{
		const float stable = StabilizeLinearValue(value);
		if (!std::isfinite(stable) || std::fabs(stable) < 1.0e-7f) return 0.0;
		const double d = static_cast<double>(stable);
		return std::round(d * 10000000.0) / 10000000.0;
	}

	static double StableRotationJsonNumber(float radians)
	{
		if (!std::isfinite(radians) || std::fabs(radians) < 1.0e-7f) return 0.0;

		constexpr double pi = 3.1415926535897932384626433832795;
		const double d = static_cast<double>(radians);
		const double degrees = d * (180.0 / pi);
		const double snappedDegrees = std::round(degrees * 100.0) / 100.0;
		if (std::fabs(degrees - snappedDegrees) <= 0.001)
		{
			return snappedDegrees * (pi / 180.0);
		}
		return std::round(d * 1000000000.0) / 1000000000.0;
	}

	void CaptureMatrixModeTRSSnapshot() const
	{
		matrixModePositionSnapshot = position;
		matrixModeRotationSnapshot = rotation;
		matrixModeScaleSnapshot = scale;
		hasMatrixModeTRSSnapshot = true;
	}

	bool HasExternalTRSWriteInMatrixMode() const
	{
		if (!matrixMode || !hasMatrixModeTRSSnapshot) return false;
		return
			position.x != matrixModePositionSnapshot.x || position.y != matrixModePositionSnapshot.y || position.z != matrixModePositionSnapshot.z ||
			rotation.x != matrixModeRotationSnapshot.x || rotation.y != matrixModeRotationSnapshot.y || rotation.z != matrixModeRotationSnapshot.z ||
			scale.x != matrixModeScaleSnapshot.x || scale.y != matrixModeScaleSnapshot.y || scale.z != matrixModeScaleSnapshot.z;
	}

	static float NormalizeDegrees360(float degrees)
	{
		if (!std::isfinite(degrees)) return 0.0f;
		degrees = std::fmod(degrees, 360.0f);
		if (degrees < 0.0f) degrees += 360.0f;
		if (degrees >= 360.0f) degrees -= 360.0f;
		return degrees;
	}

	static float RadiansToDegrees360(float radians)
	{
		return NormalizeDegrees360(DirectX::XMConvertToDegrees(radians));
	}

	static float Degrees360ToRadians(float degrees)
	{
		return DirectX::XMConvertToRadians(NormalizeDegrees360(degrees));
	}

	Math::Vector3 GetRotationDegrees360() const
	{
		return {
			RadiansToDegrees360(rotation.x),
			RadiansToDegrees360(rotation.y),
			RadiansToDegrees360(rotation.z)
		};
	}

	void SetRotationDegrees360(const Math::Vector3& degrees)
	{
		rotation = {
			Degrees360ToRadians(degrees.x),
			Degrees360ToRadians(degrees.y),
			Degrees360ToRadians(degrees.z)
		};
		matrixMode = false;
		hasMatrixModeTRSSnapshot = false;
		MarkDirty();
	}

	// 平行移動だけを差し替える。行列モードなら行列のまま書き換える。
	//
	// 行列モード中に position へ直接代入すると、UpdateCache が「外から TRS を書いた」と
	// 判断して TRS モードへ戻る。そこで localMatrix は position/rotation/scale から
	// 組み直されるため、**Decompose で表せない姿勢がその瞬間に別の姿勢へ化ける**。
	//   - ピッチ±90度付近（ジンバルロック）: yaw と roll が一意に決まらない
	//   - 非一様スケールと回転が混ざった行列: S*R*T の形に戻せない（シアーが落ちる）
	// 床や天井のように回して置いたオブジェクトを動かすと、Play開始の瞬間に傾く。
	// 行列のまま平行移動だけ差し替えれば、回転もスケールもシアーもそのまま残る。
	void SetLocalPositionPreservingMatrix(const Math::Vector3& p)
	{
		if (matrixMode)
		{
			DirectX::SimpleMath::Matrix m = localMatrix;
			m._41 = p.x;
			m._42 = p.y;
			m._43 = p.z;
			SetLocalMatrix(m);
			return;
		}

		position = p;
		MarkDirty();
	}

	// スケールだけを差し替える。行列モードでは各軸ベクトルの長さを入れ替える。
	// 長さが0の軸は向きが分からないので触らない（0から戻せなくなるのを防ぐ）。
	void SetLocalScalePreservingMatrix(const Math::Vector3& s)
	{
		if (matrixMode)
		{
			DirectX::SimpleMath::Matrix m = localMatrix;
			auto setAxisLength = [](float& x, float& y, float& z, float target)
			{
				const float length = std::sqrt(x * x + y * y + z * z);
				if (!std::isfinite(length) || length <= 1.0e-6f) return;
				const float k = target / length;
				x *= k;
				y *= k;
				z *= k;
			};
			setAxisLength(m._11, m._12, m._13, s.x);
			setAxisLength(m._21, m._22, m._23, s.y);
			setAxisLength(m._31, m._32, m._33, s.z);
			SetLocalMatrix(m);
			return;
		}

		scale = s;
		MarkDirty();
	}

	// 行列モードなら行列の基底から、そうでなければ TRS の回転から、
	// ローカル方向をワールド（親ローカル）方向へ回す。
	// 「自分の向きへ動かす」系の指定で、ジンバルロックした姿勢でも狙い通りの向きになる。
	Math::Vector3 RotateLocalDirection(const Math::Vector3& direction) const
	{
		if (matrixMode)
		{
			const DirectX::SimpleMath::Matrix& m = localMatrix;
			auto normalizedAxis = [](float x, float y, float z)
			{
				const float length = std::sqrt(x * x + y * y + z * z);
				if (!std::isfinite(length) || length <= 1.0e-6f) return Math::Vector3(0.0f, 0.0f, 0.0f);
				return Math::Vector3(x / length, y / length, z / length);
			};
			const Math::Vector3 right = normalizedAxis(m._11, m._12, m._13);
			const Math::Vector3 up = normalizedAxis(m._21, m._22, m._23);
			const Math::Vector3 forward = normalizedAxis(m._31, m._32, m._33);
			return Math::Vector3(
				right.x * direction.x + up.x * direction.y + forward.x * direction.z,
				right.y * direction.x + up.y * direction.y + forward.y * direction.z,
				right.z * direction.x + up.z * direction.y + forward.z * direction.z);
		}

		const DirectX::SimpleMath::Matrix r =
			DirectX::SimpleMath::Matrix::CreateFromYawPitchRoll(rotation.y, rotation.x, rotation.z);
		return Math::Vector3(
			r._11 * direction.x + r._21 * direction.y + r._31 * direction.z,
			r._12 * direction.x + r._22 * direction.y + r._32 * direction.z,
			r._13 * direction.x + r._23 * direction.y + r._33 * direction.z);
	}

	// 行列でローカルを指定
	void SetLocalMatrix(const DirectX::SimpleMath::Matrix& m)
	{
		localMatrix = m;
		matrixMode = true;
		dirty = true;
		SyncTRSFromLocalMatrix();
		CaptureMatrixModeTRSSnapshot();
	}

	// 行列でワールドを指定（親がいる場合は local を逆算）
	void SetWorldMatrix(const DirectX::SimpleMath::Matrix& w)
	{
		if (parent)
		{
			DirectX::SimpleMath::Matrix invP = parent->GetWorldMatrixSM();
			invP = invP.Invert();
			localMatrix = w * invP;
		}
		else
		{
			localMatrix = w;
		}
		matrixMode = true;
		dirty = true;
		SyncTRSFromLocalMatrix();
		CaptureMatrixModeTRSSnapshot();
	}

	// SimpleMath::Matrix で取得（ワールド）
	const DirectX::SimpleMath::Matrix& GetWorldMatrixSM() const
	{
		UpdateCache();
		return worldMatrix;
	}

	// SimpleMath::Matrix で取得（ローカル）
	const DirectX::SimpleMath::Matrix& GetLocalMatrixSM() const
	{
		UpdateCache();
		return localMatrix;
	}

	// 以前のインターフェース互換: XMMATRIX を返す（ワールド）
	DirectX::XMMATRIX GetMatrix() const
	{
		return (DirectX::XMMATRIX)GetWorldMatrixSM();
	}

	// ローカル行列が欲しいとき
	DirectX::XMMATRIX GetLocalMatrix() const
	{
		return (DirectX::XMMATRIX)GetLocalMatrixSM();
	}

	// ワールド位置（親子を考慮した座標）
	DirectX::XMFLOAT3 GetWorldPosition() const
	{
		const auto& w = GetWorldMatrixSM();
		return DirectX::XMFLOAT3(w._41, w._42, w._43);
	}


	DirectX::XMFLOAT4X4 m_prevWorld{};
	bool m_hasPrevWorld = false;
	void StorePrevWorld()
	{
		// Transform が保持している現在のワールド行列を保存する。
		DirectX::XMStoreFloat4x4(&m_prevWorld, GetMatrix());
		m_hasPrevWorld = true;
	}
	const DirectX::XMFLOAT4X4& GetPrevWorldMatrix() const
	{
		// 生成直後、または StorePrevWorld 未呼び出しのオブジェクトでは、不正な前フレーム行列を出力しない。
		// 現在のワールド行列を返すことで初回フレームのモーションベクトルを 0 にし、安全に扱う。
		if (!m_hasPrevWorld)
		{
			static thread_local DirectX::XMFLOAT4X4 s_fallback;
			DirectX::XMStoreFloat4x4(&s_fallback, GetMatrix());
			return s_fallback;
		}
		return m_prevWorld;
	}


private:
	void UpdateCache() const
	{
		using namespace DirectX::SimpleMath;

		// 注意:
		//  position/rotation/scale を public にしている都合で、
		//  直接代入されても dirty を検知できない。
		//  なので TRS モードは毎回組み立て直す（コストは誤差）。

		if (matrixMode && HasExternalTRSWriteInMatrixMode())
		{
			// 親子変更後は正確な Matrix を保持する。
			// ただし既存 System が public TRS を直接編集した場合は、その変更を優先する。
			Transform* self = const_cast<Transform*>(this);
			self->matrixMode = false;
			self->hasMatrixModeTRSSnapshot = false;
		}

		if (!matrixMode)
		{
			// TRS から localMatrix を毎回作り直す。
			const Matrix S = Matrix::CreateScale(scale.x, scale.y, scale.z);
			// DirectX::XMMatrixRotationRollPitchYaw(pitch, yaw, roll) の順序に合わせる。
			// SimpleMath は (yaw, pitch, roll)
			const Matrix R = Matrix::CreateFromYawPitchRoll(rotation.y, rotation.x, rotation.z);
			const Matrix T = Matrix::CreateTranslation(position.x, position.y, position.z);
			localMatrix = S * R * T;
		}
		// matrixMode のときは localMatrix が setter 経由で更新される想定。

		const Matrix parentW = parent ? parent->GetWorldMatrixSM() : Matrix::Identity;
		worldMatrix = localMatrix * parentW;
		dirty = false;
	}

	void SyncTRSFromLocalMatrix()
	{
		using namespace DirectX::SimpleMath;

		Vector3 s, t;
		Quaternion q;
		if (!localMatrix.Decompose(s, q, t))
		{
			// 不正な行列が来ても落ちないように、既定値へ戻す。
			position = { 0,0,0 };
			rotation = { 0,0,0 };
			scale = { 1,1,1 };
			return;
		}

		const Math::Vector3 rotationReference = rotation;

		const float qw = q.w;
		const float qx = q.x;
		const float qy = q.y;
		const float qz = q.z;

		const float sinp = std::clamp(2.0f * (qw * qx - qy * qz), -1.0f, 1.0f);

		float pitch = 0.0f;
		float yaw = 0.0f;
		float roll = 0.0f;

		// ピッチが±90度に近いとジンバルロックになり、yaw と roll が一意に決まらない。
		// 通常の式のまま求めると「yaw と roll の差」だけが正しい組み合わせが返り、
		// その値から行列を組み直しても**元の姿勢に戻らない**。
		// （回して置いた天井や床が、TRSを触った瞬間に十数度傾く原因になっていた）
		// ロック時は roll を0に固定し、残りを全部 yaw へ寄せる。こうすれば
		// 組み直した行列が元と一致し、Inspector の数値も人が読める値になる。
		// float の丸め幅（約1.2e-7）で「ちょうど±90度」を取りこぼさない範囲に絞る。
		// 広げすぎると、ロック手前の姿勢まで pitch を±90度へ寄せてしまい逆に誤差が増える。
		constexpr float kGimbalLockSin = 0.999999f;
		if (std::fabs(sinp) >= kGimbalLockSin)
		{
			pitch = std::copysign(DirectX::XM_PI / 2.0f, sinp);
			const Matrix rotationMatrix = Matrix::CreateFromQuaternion(q);
			yaw = std::atan2(-rotationMatrix._13, rotationMatrix._11);
			roll = 0.0f;
		}
		else
		{
			pitch = std::asin(sinp);

			const float sinyCosp = 2.0f * (qw * qy + qx * qz);
			const float cosyCosp = 1.0f - 2.0f * (qx * qx + qy * qy);
			yaw = std::atan2(sinyCosp, cosyCosp);

			const float sinrCosp = 2.0f * (qw * qz + qx * qy);
			const float cosrCosp = 1.0f - 2.0f * (qx * qx + qz * qz);
			roll = std::atan2(sinrCosp, cosrCosp);
		}

		position = StabilizeLinearVector({ t.x, t.y, t.z });
		rotation = StabilizeRotationVector({ pitch, yaw, roll }, rotationReference);
		scale = StabilizeLinearVector({ s.x, s.y, s.z });
	}




};
