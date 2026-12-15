#pragma once

// 以前はゲーム中の効果音のファイルパスと再生関数をここに持っていた。
// 今は効果音をコードから直接鳴らさない。コードはイベント（NodeGraph の Signal）を送るだけで、
// 音は各シーンの cmp_SoundEmitter の Cue と、イベントの受信ノード → Audio.PlayCue で鳴らす。
