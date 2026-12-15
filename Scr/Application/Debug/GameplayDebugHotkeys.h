#pragma once

// Play 中だけ有効な、ゲームプレイ確認用のキー操作。
//   K / L : World1 / World2 へ直接移動
//   M     : 全ステージをクリア済みにする
//   9     : Player 無敵の切り替え
//   8     : 太陽の時刻だけを止める
// テキスト入力中やウィンドウが前面にない時は反応しない。
class GameplayDebugHotkeys
{
public:
	// 毎フレーム、入力更新の後に呼ぶ。
	void Update();
};
