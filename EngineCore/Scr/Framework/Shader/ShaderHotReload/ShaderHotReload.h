#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

#include <d3dcommon.h>

// 実行中に .hlsl / .hlsli を保存すると、パイプラインを作り直して画面へ反映する仕組み。
//
// 流れ:
//   1. 記録   CachedD3DCompileFromFile などが「どのファイルを、どのエントリ・ターゲットでコンパイルしたか」を
//             RecordFileCompile へ渡す。include 先も依存ファイルとして一緒に覚える。
//   2. 監視   記録したファイルのフォルダを OS の変更通知で見張る（フォルダ内の .cpp 保存でも通知は来るが、
//             更新時刻を比べて、記録したファイルが変わった時だけ先へ進む）。
//   3. 検証   変わったファイルを使う全コンパイルを、バックグラウンドジョブでやり直す。
//             1 つでも失敗したら作り直さない。古いパイプラインのまま描画を続け、エラーをログと UI に出す。
//   4. 再構築 全部通ったら、フレームの外（Update）で GPU を待ち、Register した全員の再構築関数を呼ぶ。
//             検証で新しいバイトコードがキャッシュに入っているので、再構築時のコンパイルはキャッシュから読むだけで速い。
//
// DXC（メッシュシェーダー・DXR）のコンパイルは検証の対象外で、RecordWatchOnly で監視だけする。
// 変わった時は検証なしで再構築し、失敗した機能は従来どおり自前で無効化される。
//
// 使い方（パイプラインを持つ側）:
//   m_reloadHandle = ShaderHotReload::Instance().Register("GTAO", [this]() { return ReloadPipelines(); });
//   再構築関数ではパイプライン（PSO）だけを作り直し、定数バッファやディスクリプタには触れないこと。
//   ハンドルが破棄されると登録も外れる（プラグイン DLL のアンロード時も安全）。
class ENGINECORE_API ShaderReloadHandle
{
public:
	ShaderReloadHandle() = default;
	explicit ShaderReloadHandle(uint64_t id) : m_id(id) {}
	~ShaderReloadHandle();

	ShaderReloadHandle(ShaderReloadHandle&& other) noexcept;
	ShaderReloadHandle& operator=(ShaderReloadHandle&& other) noexcept;
	ShaderReloadHandle(const ShaderReloadHandle&) = delete;
	ShaderReloadHandle& operator=(const ShaderReloadHandle&) = delete;

	void Reset();
	bool IsRegistered() const { return m_id != 0; }

private:
	uint64_t m_id = 0;
};

class ENGINECORE_API ShaderHotReload
{
public:
	enum class State
	{
		Idle,        // 変更待ち
		Debouncing,  // 変更を検知。エディタの連続保存が落ち着くのを待っている
		Validating,  // バックグラウンドで検証コンパイル中
	};

	struct Status
	{
		State state = State::Idle;
		bool enabled = true;
		uint32_t compileRecords = 0;   // 記録したコンパイルの数
		uint32_t watchedFiles = 0;     // 監視しているファイル数（include 含む）
		uint32_t watchedFolders = 0;
		uint32_t reloaders = 0;        // Register された再構築関数の数
		uint32_t reloadCount = 0;      // 起動からの再構築回数
		double lastReloadMs = 0.0;     // 直近の再構築にかかった時間（GPU 待ち込み）
		std::string lastMessage;       // 直近の結果（成功・失敗の要約）
		std::string lastErrors;        // 直近の検証エラー（コンパイラの出力）。成功したら空
	};

	static ShaderHotReload& Instance();

	// ---- 記録（コンパイルする側から呼ぶ。どのスレッドからでもよい）----
	void RecordFileCompile(const std::filesystem::path& source,
		const D3D_SHADER_MACRO* defines,
		const char* entry,
		const char* target,
		unsigned int flags1,
		unsigned int flags2);
	void RecordWatchOnly(const std::filesystem::path& source);

	// ---- 再構築関数の登録 ----
	// name はログと UI 用（静的な文字列を渡すこと）。reload は成功したら true を返す。
	[[nodiscard]] ShaderReloadHandle Register(const char* name, std::function<bool()> reload);

	// ---- メインスレッドから毎フレーム（コマンドリストを記録していないタイミングで）呼ぶ ----
	void Update();

	// 変更が無くても全員を作り直す（UI の「今すぐ再読み込み」用）。次の Update で実行される。
	void RequestReloadAll();

	void SetEnabled(bool enabled);
	bool IsEnabled() const;
	Status GetStatus() const;

	// 監視ハンドルとジョブの結果を片付ける。終了時に呼ぶ。
	void Shutdown();

private:
	friend class ShaderReloadHandle;
	void Unregister(uint64_t id);

	ShaderHotReload();
	~ShaderHotReload();
	ShaderHotReload(const ShaderHotReload&) = delete;
	ShaderHotReload& operator=(const ShaderHotReload&) = delete;

	struct Impl;
	Impl* m_impl = nullptr;
};

// メモリ上の HLSL を、バックグラウンドスレッドで先にコンパイルしてバイトコードキャッシュへ入れておく。
// 初めて描く瞬間（ビルド直後の初回など）にメインスレッドでコンパイルして固まるのを防ぐ。
// 引数は CachedD3DCompile に渡すものと同じにすること（キャッシュのキーになる）。
// 既にキャッシュがあれば何もしない。JobSystem が動いていない時は何もしない（その場で固まらせない）。
ENGINECORE_API void PrewarmShaderBytecodeAsync(
	std::string source,
	std::string sourceName,
	std::string entry,
	std::string target,
	unsigned int flags1,
	unsigned int flags2);
