# HotReload ソース生成テンプレート

エディタの「ソース生成」で作られる `.h` / `.cpp` / `.json` の元になるファイルです。
ここを書き換えるだけで生成内容が変わります（EngineCore の再ビルドは不要。生成時に毎回読み込みます）。

読み込み処理は `../SourceTemplates.cpp`。

## フォルダ構成

種類ごとに 1 フォルダ。フォルダ名とファイル名は種類名で揃えています。

```
Templates/
├─ PluginGameObject/   obj_* クラス (GameObject)        PluginGameObject.h.tmpl / .cpp.tmpl
├─ PluginCommandOnly/  obj_* コマンド / Tick            PluginCommandOnly.h.tmpl / .cpp.tmpl
├─ EcsInstaller/       ecs_* インストーラ               EcsInstaller.h.tmpl / .cpp.tmpl
├─ EcsComponent/       cmp_* コンポーネント             EcsComponent.h.tmpl / .cpp.tmpl
├─ EcsSystem/          sys_* システム                   EcsSystem.h.tmpl / .cpp.tmpl
├─ PluginScene/        scn_* シーン                     PluginScene.h.tmpl / .cpp.tmpl
├─ SceneJson/          tra_* / lod_* シーン JSON         SceneJson.json.tmpl
└─ Examples/           手書きプラグインの参考例（生成には使わない・ビルド対象外）
```

種類とファイル名の対応は `../SourceTemplates.cpp` の `HeaderTemplateFileName` / `CppTemplateFileName` にあります。
種類を増やすときは、ここにフォルダを足してから、その 2 つの関数に 1 行ずつ追加してください。

## プレースホルダー

`{{KEY}}` の形で書くと、生成時に置き換わります。未定義のキーを書くと生成はエラーになります。

| キー | 中身 | 使える場所 |
|---|---|---|
| `{{NAME}}` | クラス名（例: `obj_Foo`） | 全 .h / .cpp |
| `{{NS}}` | 生成コード用の名前空間（`HRGen_` + NAME） | 全 .h / .cpp |
| `{{FACTORY_KEY_EXPR}}` | ファクトリキーの式。NAME と同じなら `HOTRELOAD_TYPE_KEY(NAME)`、違えば `"キー"` | .cpp |
| `{{CATEGORY}}` | カテゴリ名（C++ 文字列リテラル用にエスケープ済み。`"` で囲んで使う） | .cpp |
| `{{AUTO_SPAWN}}` | 自動スポーン ON のときの呼び出し文。OFF なら空 | .cpp |
| `{{SCENE_FILE}}` | シーン JSON のパス（`Data/Scene/NAME.json`、エスケープ済み） | .cpp |

値が空のプレースホルダーだけが書かれた行（例: 自動スポーン OFF のときの `{{AUTO_SPAWN}}` の行）は、行ごと消えます。

ファイルは UTF-8 で保存してください（BOM は付いていても外して出力します）。

## ECS Component / System 生成規約（2026-11）

* `EcsComponent` と `EcsSystem` の**クラス実体は `namespace ECS` 内**に生成します。
  既存の登録関数 `Register_cmp_*` / `Register_sys_*` はグローバルに残します。
* `using cmp_* = ECS::cmp_*` / `using sys_* = ECS::sys_*` は、従来のコードと
  文字列化マクロの **登録キー (`cmp_*` / `sys_*`) を維持するための互換名**です。
  登録マクロへ `ECS::cmp_*` を直接渡すと文字列キーまで変わるため、
  登録時の型名は既存の `cmp_*` を使用してください。
* `.h` はメンバーと宣言だけにし、`ExposeToEditor` / `SaveData` /
  `LoadData` / `Update` は `.cpp` に定義します。ImGuiの重いヘッダーは
  Componentの `.h` に追加しません。
* Inspectorの日本語表示は `表示名###従来ID` を基本とします。
  JSONキー (`value`, `enabled`) は表示名と無関係なので変更しません。
* 既存ファイルの更新は自動で上書きされません (`WriteFileIfMissing`)。
  テンプレート変更は**新しく作成するファイル**だけに反映されます。
