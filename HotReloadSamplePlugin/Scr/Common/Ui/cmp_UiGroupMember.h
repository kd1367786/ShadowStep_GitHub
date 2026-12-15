#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>


#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace ECS
{
	// UIをグループ単位で表示/非表示にするためのメンバー設定。
	// 例: Options.Root / Options.Tab.Graphics / Options.Tab.Sound
	struct cmp_UiGroupMember : public IComponent
	{
		bool enabled = true;
		std::string groupName = "Options.Root";

		// Sceneロード直後にsys_UiGroupが一度だけ反映する初期表示状態。
		bool startVisible = true;
		bool visible = true;
		bool startInteractable = true;
		bool interactable = true;
		bool applyStartStateOnSceneStart = true;
		// Node/Inspectorで変えた現在状態をstartVisible/startInteractable/startActiveにも反映する。
		// これをONにすると、実行後にSaveしたJSONでも表示/非表示状態が次回ロード時に維持される。
		bool syncCurrentStateToStartState = true;

		// 表示とは別に、EntityのUpdate系(PreUpdate/Update/PostUpdate)をグループで止めたい時に使う。
		bool startActive = true;
		bool active = true;
		bool affectEntityUpdateControl = false;
		uint32_t entityUpdatePhaseMask = 0x7u; // bit0=PreUpdate / bit1=Update / bit2=PostUpdate

		// 何をグループ制御の対象にするか。特殊な子表示を個別制御したい時はOFFにする。
		bool affectSpriteRenderer = true;
		bool affectStringRender = true;
		bool affectCollisionNode2D = true;
		bool affectCollider2D = true;
		bool affectUiTween2D = true;
		bool affectHoverScale2D = true;
		bool affectSettingWidget2D = true;
		bool affectSettingCheckBox2D = true;
		bool affectSettingSlider2D = true;
		bool affectSettingList2D = true;
		bool affectScrollView2D = true;
		bool affectDescendantEntities = false;

		// Runtime only。保存しない。
		bool runtimeStartApplied = false;
		std::string runtimeStatus = "UI Group待機中";

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void DrawPhaseMaskEditor();


		void DrawGroupNameEditor(World* world);


		void ExposeToEditor() override;

		void ExposeToEditorWithContext(World* world, Entity entity);

	};
}

