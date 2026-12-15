#pragma once

#include <cstdint>
#include <memory>
#include <string>

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

// =====================================================================
// RivePuppet: Rive（*.riv）のキャラクターを1体動かして描く。
//
// rive-runtime（MyLibrary/Rive）を使うのはこのクラスの .cpp だけにしてある。
// rive は DirectX-Headers の d3d12.h を使うので、エンジン側のヘッダー（Windows SDK の d3d12.h）と
// 同じ翻訳単位で混ぜない。ここで受け渡すのは D3D12 のポインターと数値だけ。
//
// rive の描画（RenderContext）は全部のパペットで1つを共有する。
// rive は描く時にシェーダーをその場でコンパイルする（D3DCompile。1回に数秒かかる）ので、
// StartSharedWarmup で別スレッドに先に済ませておく（*.riv を全部取り込んで1回ずつ描く）。
// 準備が終わるまで（IsSharedReady が false の間）パペットは描かれず、入力は取り込んだ時にまとめて入る。
//
// 使い方（毎フレーム）:
//   最初に1回   : StartSharedWarmup(device, "Asset/Puppet2D")
//   Update 中   : Prepare → SetNumber / SetBool / FireTrigger → Advance(dt)
//   Sprite2D 中 : Render(cmd, target, ...)  ※コマンドリストが開いている時に呼ぶ
//   終わる時    : GPU を待ってから ShutdownShared
// 描画先は DXGI_FORMAT_R8G8B8A8_UNORM（RENDER_TARGET と UNORDERED_ACCESS を許可）で、
// D3D12_RESOURCE_STATE_COMMON で渡し、COMMON に戻して返す。出力は乗算済みアルファ・sRGB の値のまま。
// =====================================================================
class RivePuppet final
{
public:
	// ---- 全パペットで共有する描画 ----
	// 別スレッドで、共有の描画を作り、warmDirUtf8 の下の *.riv を全部取り込んで1回ずつ描く（シェーダーのコンパイル）。
	// 取り込んだファイルは覚えておき、同じファイルを開くパペットはそれを使う。2回目以降の呼び出しは何もしない。
	static void StartSharedWarmup(ID3D12Device* device, const std::string& warmDirUtf8);
	static bool IsSharedReady();
	// 共有の描画を手放す（プラグインを外す時）。GPU を待ってから呼ぶ。準備中なら終わるのを待つ。
	static void ShutdownShared();

	RivePuppet();
	~RivePuppet();
	RivePuppet(const RivePuppet&) = delete;
	RivePuppet& operator=(const RivePuppet&) = delete;

	// ファイルを読む（GPU はまだ使わない）。描くための取り込みは Prepare で行う。
	bool LoadFile(const std::string& pathUtf8, std::string& outError);
	bool IsLoaded() const;

	// 共有の描画の準備ができていたら取り込む（先に取り込んであればそれを使う）。取り込めていれば true。
	// 準備中は false で outError は空。失敗した時は false で outError に理由。
	bool Prepare(std::string& outError);
	bool IsReady() const;

	// ステートマシンの入力。無い名前は何もしない（戻り値 false）。
	bool HasNumber(const char* name) const;
	bool HasBool(const char* name) const;
	bool HasTrigger(const char* name) const;
	bool SetNumber(const char* name, float value);
	bool SetBool(const char* name, bool value);
	bool FireTrigger(const char* name);

	// ステートマシンを進めて、姿勢を決める（CPU だけ）。取り込む前は何もしない（登場の動きを最初から見せるため）。
	void Advance(float seconds);

	// アートボードの (centerX, centerY) を中心に一辺 viewSize の範囲を、描画先（size x size）へ描く。
	// 座標はアートボードの中心が原点・+Y が上（Puppet2D のキャンバスと同じ向き）。
	// 描画は全パペットで共有なので、frameNumber はエンジンのフレームの番号（このフレームの GPU フェンスの値。1 以上）、
	// safeFrameNumber は GPU が終えた番号（完了したフェンスの値）を渡す。同じフレームで何体描いても同じ番号でよい。
	// 取り込む前は描かずに false（outError は空）。
	bool Render(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, uint32_t size,
		float centerX, float centerY, float viewSize, uint64_t frameNumber, uint64_t safeFrameNumber, std::string& outError);

	// アートボード全体を、描画先（width x height）いっぱいに描く。縦横比が違う時は収まるように縮めて中央へ寄せる。
	// タイトルロゴのような横長の絵に使う（決まりは Render と同じ）。
	bool RenderFit(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, uint32_t width, uint32_t height,
		uint64_t frameNumber, uint64_t safeFrameNumber, std::string& outError);

	float ArtboardWidth() const;
	float ArtboardHeight() const;

private:
	bool DrawArtboard(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
		uint32_t width, uint32_t height, const float* xf6, float centerX, float centerY, float viewSize,
		uint64_t frameNumber, uint64_t safeFrameNumber, std::string& outError);

	struct Impl;
	std::unique_ptr<Impl> m_impl;
};
