#include "Pch.h"
#include <type_traits>
#include "cmp_TreeGrowth.h"

#include <imgui_stdlib.h>

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	float TreeGrowth_Clamp(float value, float fallback, float minValue, float maxValue)
	{
		if (!std::isfinite(value)) return fallback;
		return std::clamp(value, minValue, maxValue);
	}

	void TreeGrowth_SanitizeScale(DirectX::XMFLOAT3& value, float fallback)
	{
		value.x = TreeGrowth_Clamp(value.x, fallback, 0.0f, 100.0f);
		value.y = TreeGrowth_Clamp(value.y, fallback, 0.0f, 100.0f);
		value.z = TreeGrowth_Clamp(value.z, fallback, 0.0f, 100.0f);
	}

	bool TreeGrowth_EditScale(const char* label, DirectX::XMFLOAT3& value)
	{
		float xyz[3]{ value.x, value.y, value.z };
		if (ImGui::DragFloat3(label, xyz, 0.01f, 0.0f, 100.0f, "%.3f"))
		{
			value = { xyz[0], xyz[1], xyz[2] };
			return true;
		}
		return false;
	}

	// ---- 段階の時間配分 ----
	// stageThresholds はイージング後の成長度(0〜1)で保存されているため、そのままでは
	// 「何時間目に切り替わるか」「全体の何%か」が分からない。編集UIは「成長開始からの時間」で扱い、
	// 保存時だけ成長度へ直す。実行時の計算(ResolveStage)は従来どおり。
	using TreeStageHours = std::array<float, ECS::cmp_TreeGrowth::kMaxStages + 1>;

	// 前後の境目が詰まっていて lo > hi になっても std::clamp の前提を崩さない。
	float TreeGrowth_ClampBetween(float value, float lo, float hi)
	{
		if (hi < lo) hi = lo;
		return std::clamp(value, lo, hi);
	}

	// b[0]=0, b[i]=段階iが始まる時間, b[count]=Growth Hours（成長開始からの時間。芽が出るまでの待ちは含まない）
	TreeStageHours TreeGrowth_GetStageBoundaryHours(const ECS::cmp_TreeGrowth& tree)
	{
		TreeStageHours b{};
		const int count = tree.StageCountSafe();
		const float growth = (std::max)(tree.growthHours, 0.0001f);
		b[0] = 0.0f;
		for (int i = 1; i < count; ++i)
		{
			const float raw = tree.RawProgressForEased(tree.stageThresholds[static_cast<size_t>(i)]);
			b[static_cast<size_t>(i)] = std::clamp(raw * growth, b[static_cast<size_t>(i - 1)], growth);
		}
		b[static_cast<size_t>(count)] = growth;
		return b;
	}

	void TreeGrowth_SetStageBoundaryHours(ECS::cmp_TreeGrowth& tree, const TreeStageHours& b)
	{
		const int count = tree.StageCountSafe();
		const float growth = (std::max)(tree.growthHours, 0.0001f);
		tree.stageThresholds[0] = 0.0f;
		for (int i = 1; i < count; ++i)
		{
			const float raw = std::clamp(b[static_cast<size_t>(i)] / growth, 0.0f, 1.0f);
			tree.stageThresholds[static_cast<size_t>(i)] = ECS::cmp_TreeGrowth::Ease01(raw, tree.easeMode);
		}
		// 使っていない段階は満開に寄せ、昇順を保つ。
		for (int i = count; i < ECS::cmp_TreeGrowth::kMaxStages; ++i)
		{
			tree.stageThresholds[static_cast<size_t>(i)] = 1.0f;
		}
	}

	std::string TreeGrowth_StageLabel(const ECS::cmp_TreeGrowth& tree, int stage)
	{
		const size_t index = static_cast<size_t>(stage);
		std::string name;
		if (tree.UsesStageModels())
		{
			const std::string& path = tree.stageModelPaths[index];
			const size_t slash = path.find_last_of("/\\");
			name = slash == std::string::npos ? path : path.substr(slash + 1);
			const size_t dot = name.find_last_of('.');
			if (dot != std::string::npos) name.resize(dot);
		}
		else
		{
			name = tree.stageEntityNames[index];
		}
		std::string label = "段階" + std::to_string(stage);
		if (!name.empty()) label += " " + name;
		return label;
	}

	ImU32 TreeGrowth_StageColor(int stage, int alpha = 255)
	{
		static const ImU32 rgb[] = {
			IM_COL32(120, 200, 110, 0), IM_COL32(70, 170, 210, 0), IM_COL32(150, 120, 220, 0), IM_COL32(220, 150, 80, 0) };
		return rgb[std::clamp(stage, 0, 3)] | (static_cast<ImU32>(alpha) << IM_COL32_A_SHIFT);
	}

	// ---- 一生の時間配分（芽 → 木 → 枯れ木） ----
	// 見た目の段階ごとに「表示されている時間」で扱う。最後の段階（木）は満開の後も
	// 枯れ木へ変わるまで続くので、その長さ = 最後の段階の成長部分 + Wither Delay Hours。
	// 「最後の段階に入ってから満開までの時間（growPart）」は編集しても保つ。
	// 段階しきい値 1.0（木が出た瞬間に満開）のデータなら growPart = 0 で、
	// 芽の長さ = Growth Hours、木の長さ = Wither Delay Hours になる。
	struct TreeLifeSpans
	{
		std::array<float, ECS::cmp_TreeGrowth::kMaxStages> lengths{};
		int count = 1;
		float growPart = 0.0f;
		bool wither = false;

		float Total() const
		{
			float sum = 0.0f;
			for (int i = 0; i < count; ++i) sum += lengths[static_cast<size_t>(i)];
			return sum;
		}
	};

	TreeLifeSpans TreeGrowth_GetLifeSpans(const ECS::cmp_TreeGrowth& tree)
	{
		TreeLifeSpans s;
		s.count = tree.StageCountSafe();
		// Enable Wither だけで決める。Drive Stages 等の条件で編集欄が出たり消えたりしないように。
		// 条件が揃わず実際には枯れない時は、エディタ側で警告を出す。
		s.wither = tree.enableWither;
		const TreeStageHours b = TreeGrowth_GetStageBoundaryHours(tree);
		for (int i = 0; i < s.count; ++i)
		{
			const size_t index = static_cast<size_t>(i);
			s.lengths[index] = (std::max)(b[index + 1] - b[index], 0.0f);
		}
		s.growPart = s.lengths[static_cast<size_t>(s.count - 1)];
		if (s.wither) s.lengths[static_cast<size_t>(s.count - 1)] += (std::max)(tree.witherDelayHours, 0.0f);
		return s;
	}

	void TreeGrowth_SetLifeSpans(ECS::cmp_TreeGrowth& tree, TreeLifeSpans s)
	{
		const int count = s.count;
		const size_t lastIndex = static_cast<size_t>(count - 1);
		for (int i = 0; i < count; ++i)
		{
			float& len = s.lengths[static_cast<size_t>(i)];
			if (!std::isfinite(len)) len = 0.0f;
			len = std::clamp(len, 0.0f, 10000.0f);
		}

		float lastLength = s.lengths[lastIndex];
		float growPart = s.wither ? std::clamp(s.growPart, 0.0f, lastLength) : lastLength;

		TreeStageHours b{};
		for (int i = 1; i < count; ++i)
		{
			b[static_cast<size_t>(i)] = b[static_cast<size_t>(i - 1)] + s.lengths[static_cast<size_t>(i - 1)];
		}
		float growth = b[lastIndex] + growPart;
		// Growth Hours は 0 にできない。足りない分は最後の段階の成長部分で補う。
		if (growth < 0.01f)
		{
			growPart += 0.01f - growth;
			growth = 0.01f;
			if (lastLength < growPart) lastLength = growPart;
		}
		b[static_cast<size_t>(count)] = growth;

		tree.growthHours = growth;
		if (s.wither) tree.witherDelayHours = (std::max)(lastLength - growPart, 0.0f);
		TreeGrowth_SetStageBoundaryHours(tree, b);
	}

	// ==== インスペクター ====
	// 見た目の段階（芽 → 木 → … → 枯れ木）ごとに1枚のカードへ、その段階の
	// モデル・時間・大きさ・確認ボタンをまとめる。時間・モデル・大きさを別々のセクションに
	// 分けると、同じ段階の設定があちこちに散らばって追えなくなるため。
	const ImU32 kTreeWitherColor = IM_COL32(150, 98, 52, 255);
	const ImU32 kTreeOffColor = IM_COL32(80, 80, 86, 255);
	const ImVec4 kTreeWarnColor{ 1.0f, 0.6f, 0.3f, 1.0f };

	float TreeGrowth_HalfWidth()
	{
		return (std::max)(ImGui::GetContentRegionAvail().x * 0.5f - ImGui::GetStyle().ItemSpacing.x, 60.0f);
	}

	void TreeGrowth_Swatch(ImU32 color)
	{
		const ImVec2 p = ImGui::GetCursorScreenPos();
		const float sw = ImGui::GetTextLineHeight();
		ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + sw, p.y + sw), color, 2.0f);
		ImGui::Dummy(ImVec2(sw, sw));
		ImGui::SameLine();
	}

	// 段階 i が始まる時間（成長開始から）。edge[count] は枯れ木になる時間（枯れない時は満開）。
	std::array<float, ECS::cmp_TreeGrowth::kMaxStages + 1> TreeGrowth_LifeEdges(const TreeLifeSpans& s)
	{
		std::array<float, ECS::cmp_TreeGrowth::kMaxStages + 1> edge{};
		for (int i = 0; i < s.count; ++i)
		{
			edge[static_cast<size_t>(i + 1)] = edge[static_cast<size_t>(i)] + s.lengths[static_cast<size_t>(i)];
		}
		return edge;
	}

	// 段階 i（または枯れ木）が始まる累計時間。Play中の「ここへ」ボタン用。
	float TreeGrowth_StageStartAccumulated(const ECS::cmp_TreeGrowth& tree, const TreeLifeSpans& s, int stage)
	{
		const auto edge = TreeGrowth_LifeEdges(s);
		return tree.startDelayHours + edge[static_cast<size_t>(std::clamp(stage, 0, s.count))];
	}

	// 実際に動かない設定を、理由つきで並べる。
	void TreeGrowth_DrawWarnings(const ECS::cmp_TreeGrowth& tree)
	{
		auto warn = [](const char* text) { ImGui::TextColored(kTreeWarnColor, "%s", text); };
		if (!tree.driveStageEntities)
		{
			warn("「段階でモデルを切り替える」がOFF: モデルは変わらず、大きさだけが育ちます。");
		}
		else if (tree.UsesStageModels())
		{
			for (int i = 0; i < tree.StageCountSafe(); ++i)
			{
				if (tree.stageModelPaths[static_cast<size_t>(i)].empty())
				{
					ImGui::TextColored(kTreeWarnColor, "段階%d のモデルが未設定です。", i);
				}
			}
		}
		if (tree.enableWither && !tree.WitherUsable())
		{
			if (!tree.driveStageEntities || !tree.UsesStageModels())
				warn("枯れ木は「段階でモデルを切り替える」ON + 切り替え方法「モデル差し替え」の時だけ働きます。");
			else if (tree.witherModelPath.empty())
				warn("枯れ木のモデルが未設定です。");
		}
	}

	// Play中の今の状態と、Solo表示中の切り替え。どちらも「段階と時間」の先頭に1か所だけ出す。
	void TreeGrowth_DrawNowBar(ECS::cmp_TreeGrowth& tree, const TreeLifeSpans& s)
	{
		if (tree.runtimeInitialized)
		{
			const char* phase = "成長中";
			if (tree.runtimeAccumulatedHours < tree.startDelayHours) phase = "芽が出る前";
			else if (tree.runtimeAccumulatedHours >= tree.FullGrownHours()) phase = "満開";
			if (tree.WitherUsable() && tree.runtimeWitherT >= 0.0f) phase = "枯れ木";
			// 表の「いつ」と同じ物差し（Play開始から）で出す。
			ImGui::Text("今: %.1f h（%s）", tree.ToHoursFromPlayStart(tree.runtimeAccumulatedHours), phase);
			if (tree.runtimeHoursToNextChange > 0.0f)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("／ 次の変化まで %.1f h", tree.runtimeHoursToNextChange);
			}
			ImGui::TextDisabled("各段階の「ここへ」でその時点へ跳べます。");
			return;
		}

		const int display = tree.DisplayStageCount();
		if (tree.editorSoloStage >= 0 && tree.editorSoloStage < display)
		{
			const std::string label = tree.IsWitherStage(tree.editorSoloStage)
				? std::string("枯れ木")
				: TreeGrowth_StageLabel(tree, tree.editorSoloStage);
			ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Solo表示中: %s", label.c_str());
			ImGui::SameLine();
			int showEnd = tree.editorSoloShowEnd ? 1 : 0;
			ImGui::RadioButton("始まりの大きさ", &showEnd, 0);
			ImGui::SameLine();
			ImGui::RadioButton("終わりの大きさ", &showEnd, 1);
			tree.editorSoloShowEnd = showEnd != 0;
			ImGui::SameLine();
			if (ImGui::SmallButton("全部表示")) tree.editorSoloStage = -1;
		}
		(void)s;
	}

	// 各カードの右上のボタン。停止中は Solo（その段階だけ表示）、Play中は「ここへ」（その時点へ跳ぶ）。
	void TreeGrowth_DrawStageActionButton(ECS::cmp_TreeGrowth& tree, const TreeLifeSpans& s, int stage)
	{
		if (tree.runtimeInitialized)
		{
			if (ImGui::SmallButton("ここへ"))
			{
				tree.runtimeAccumulatedHours = TreeGrowth_StageStartAccumulated(tree, s, stage);
			}
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("この段階が始まる時点へ跳びます（Play中のみ）。");
			return;
		}
		const bool usable = tree.driveStageEntities;
		const bool isSolo = tree.editorSoloStage == stage;
		if (!usable || isSolo) ImGui::BeginDisabled();
		if (ImGui::SmallButton("単独###Solo")) tree.editorSoloStage = stage;
		if (!usable || isSolo) ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		{
			ImGui::SetTooltip(usable
				? "この段階だけを表示して大きさを確認します（停止中のみ）。"
				: "「段階でモデルを切り替える」がOFFの時は使えません。");
		}
	}

	// 段階の構成（切り替えるか / 切り替え方法 / 段階の数）。時間の割り振りより先に決める。
	// 戻り値: 構成が変わった（このフレームの時間編集は捨てる）。
	bool TreeGrowth_DrawStructure(ECS::cmp_TreeGrowth& tree)
	{
		bool changed = false;
		changed |= ImGui::Checkbox("段階でモデルを切り替える", &tree.driveStageEntities);
		if (!tree.driveStageEntities) ImGui::BeginDisabled();
		ImGui::SetNextItemWidth(TreeGrowth_HalfWidth());
		changed |= ImGui::Combo("切り替え方法", &tree.stageSource, "モデル差し替え（推奨）\0段階ごとに別Entity（旧方式）\0");
		if (!tree.driveStageEntities) ImGui::EndDisabled();

		// 段階数を増やした時は、最後の段階を等分して新しい段階の境目を作る（他の配分は崩さない）。
		const int prevCount = tree.StageCountSafe();
		ImGui::SetNextItemWidth(TreeGrowth_HalfWidth());
		if (ImGui::SliderInt("段階の数（枯れ木を除く）", &tree.stageCount, 1, ECS::cmp_TreeGrowth::kMaxStages))
		{
			const int newCount = tree.StageCountSafe();
			if (newCount > prevCount)
			{
				const float last = prevCount >= 2 ? tree.stageThresholds[static_cast<size_t>(prevCount - 1)] : 0.0f;
				for (int i = prevCount; i < newCount; ++i)
				{
					const float t = static_cast<float>(i - prevCount + 1) / static_cast<float>(newCount - prevCount + 1);
					tree.stageThresholds[static_cast<size_t>(i)] = last + (1.0f - last) * t;
				}
			}
			if (tree.editorSoloStage >= tree.DisplayStageCount()) tree.editorSoloStage = -1;
			changed = true;
		}
		return changed;
	}

	// 時間の表。時間を入力できるのはここだけ。
	//   各段階の時間を直接入力し、合計は自動で出すだけ。
	//   枯れ木には時間が無い（最後の段階の時間が終わったら、ずっと枯れ木）。
	// 戻り値: 段階の時間が変わった（呼び出し側で TreeGrowth_SetLifeSpans する）。
	bool TreeGrowth_DrawTimeTable(ECS::cmp_TreeGrowth& tree, TreeLifeSpans& s)
	{
		bool changed = false;
		const auto edge = TreeGrowth_LifeEdges(s);

		// 芽が出る時刻（Play開始から）。マイナスなら開始時点でもう育っていて、巻き戻すと芽へ戻る。
		{
			float sprout = tree.sproutAtHours;
			ImGui::SetNextItemWidth(TreeGrowth_HalfWidth());
			if (ImGui::InputFloat("芽が出る時刻（Play開始から）", &sprout, 0.5f, 1.0f, "%.1f h"))
			{
				tree.sproutAtHours = std::clamp(std::isfinite(sprout) ? sprout : 0.0f, -10000.0f, 10000.0f);
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("マイナス: Play開始より前に芽が出ている（開始時はもう育った姿。巻き戻すと芽へ）。\nプラス: Play開始からその時間たってから芽が出る。");
			}
			// よく使う置き方を1クリックで。その姿の始まりから Play を始める。
			ImGui::TextUnformatted("Play開始時の姿:");
			for (int i = 0; i < s.count; ++i)
			{
				ImGui::SameLine();
				ImGui::PushID(3000 + i);
				if (ImGui::SmallButton(TreeGrowth_StageLabel(tree, i).c_str())) tree.sproutAtHours = -edge[static_cast<size_t>(i)];
				ImGui::PopID();
			}
			if (s.wither)
			{
				ImGui::SameLine();
				if (ImGui::SmallButton("枯れ木##startAs")) tree.sproutAtHours = -s.Total();
			}
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("その姿になった瞬間から Play を始めます（芽が出る時刻を自動で設定）。");
		}
		const float sprout = tree.sproutAtHours;

		auto hoursInput = [](const char* id, float& value) -> bool
		{
			ImGui::SetNextItemWidth(-FLT_MIN);
			float v = value;
			if (ImGui::InputFloat(id, &v, 0.5f, 1.0f, "%.1f h"))
			{
				value = std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 10000.0f);
				return true;
			}
			return false;
		};

		const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
		if (ImGui::BeginTable("##TreeTime", 3, flags))
		{
			ImGui::TableSetupColumn("見た目", ImGuiTableColumnFlags_WidthStretch, 1.2f);
			ImGui::TableSetupColumn("時間（ゲーム内）", ImGuiTableColumnFlags_WidthStretch, 1.3f);
			ImGui::TableSetupColumn("いつ（Play開始から）", ImGuiTableColumnFlags_WidthStretch, 1.2f);
			ImGui::TableHeadersRow();

			for (int i = 0; i < s.count; ++i)
			{
				const size_t index = static_cast<size_t>(i);
				const bool last = (i == s.count - 1);
				ImGui::PushID(i);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				TreeGrowth_Swatch(TreeGrowth_StageColor(i));
				ImGui::TextUnformatted(TreeGrowth_StageLabel(tree, i).c_str());

				ImGui::TableNextColumn();
				if (hoursInput("##len", s.lengths[index]))
				{
					// 最後の段階が短くなった時だけ、その中の「満開まで」も詰める（長さを超えないように）。
					if (last) s.growPart = (std::min)(s.growPart, s.lengths[index]);
					changed = true;
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip(last
						? (s.wither ? "この見た目でいる時間。終わると枯れ木になります。" : "この見た目でいる時間。終わると満開で止まります。")
						: "この見た目でいる時間。終わると次の段階へ変わります。");
				}

				ImGui::TableNextColumn();
				const float from = sprout + edge[index];
				const float to = sprout + edge[index + 1];
				ImGui::Text("%.1f 〜 %.1f h", from, to);
				// Play開始（0h）がこの段階の中なら印を付ける。最後の段階で枯れない時は以降ずっと。
				const bool startsHere = from <= 0.0f && (0.0f < to || (last && !s.wither));
				if (startsHere)
				{
					ImGui::SameLine();
					ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "◀ Play開始");
				}
				ImGui::PopID();
			}

			// 枯れ木（時間なし）
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			TreeGrowth_Swatch(s.wither ? kTreeWitherColor : kTreeOffColor);
			ImGui::TextUnformatted("枯れ木");
			ImGui::TableNextColumn();
			ImGui::TextDisabled(s.wither ? "ずっと（時間なし）" : "枯れない（下の「枯れ木」でON）");
			ImGui::TableNextColumn();
			if (s.wither)
			{
				ImGui::Text("%.1f h 〜", sprout + s.Total());
				if (sprout + s.Total() <= 0.0f)
				{
					ImGui::SameLine();
					ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "◀ Play開始");
				}
			}
			else
			{
				ImGui::TextDisabled("-");
			}

			ImGui::EndTable();
		}

		if (sprout > 0.0f)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Play開始時はまだ芽が出ていません（%.1f h 後に芽）。", sprout);
		}
		// 合計（自動）。入力はできない。
		ImGui::Text("%s: %.1f h", s.wither ? "芽から枯れ木まで" : "芽から育ちきるまで", s.Total());
		ImGui::SameLine();
		ImGui::TextDisabled("（自動）");
		if (tree.runtimeInitialized)
		{
			ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "Play中に変えた値も、停止後にそのまま残ります。");
		}
		return changed;
	}

	// 成長段階のカード。モデル / 大きさ / 確認ボタン。時間は上の表で編集する。
	void TreeGrowth_DrawStageCard(ECS::cmp_TreeGrowth& tree, const TreeLifeSpans& s, int i)
	{
		const size_t index = static_cast<size_t>(i);

		ImGui::PushID(i);
		ImGui::Spacing();
		TreeGrowth_Swatch(TreeGrowth_StageColor(i));
		ImGui::SeparatorText(TreeGrowth_StageLabel(tree, i).c_str());
		TreeGrowth_DrawStageActionButton(tree, s, i);

		// モデル
		if (!tree.driveStageEntities) ImGui::BeginDisabled();
		if (tree.UsesStageModels())
		{
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 90.0f);
			ImGui::InputText("##model", &tree.stageModelPaths[index]);
			ImGui::SameLine();
			if (ImGui::SmallButton("..."))
			{
				std::string picked;
				if (ECS::cmp_ModelRenderer::OpenModelFileDialog(picked))
				{
					tree.stageModelPaths[index] = ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(picked);
				}
			}
			ImGui::SameLine();
			ImGui::TextUnformatted("モデル");
		}
		else
		{
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 90.0f);
			ImGui::InputText("Entity名", &tree.stageEntityNames[index]);
		}
		if (!tree.driveStageEntities) ImGui::EndDisabled();

		// 大きさ
		ImGui::Checkbox("この段階の大きさを指定する", &tree.stageUseCustomScale[index]);
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("OFF: 置いた倍率に「全体の大きさ」の倍率を掛けて育てます。\nON: 下の始まり → 終わりの 倍率 そのものを使います。");
		}
		if (tree.stageUseCustomScale[index])
		{
			TreeGrowth_EditScale("始まり", tree.stageStartScale[index]);
			ImGui::SameLine();
			if (ImGui::SmallButton("配置Scale##start"))
			{
				tree.editorCaptureStage = i;
				tree.editorCaptureToEnd = false;
			}
			TreeGrowth_EditScale("終わり", tree.stageEndScale[index]);
			ImGui::SameLine();
			if (ImGui::SmallButton("配置Scale##end"))
			{
				tree.editorCaptureStage = i;
				tree.editorCaptureToEnd = true;
			}
		}
		ImGui::PopID();
	}

	// 枯れ木のカード。ON/OFF・モデル・縮み方を1か所で編集する。
	// 枯れるまでの時間は「最後の段階の長さ」なので、ここには表示だけを出す。
	// 戻り値: ON/OFF を切り替えた（このフレームの時間編集は捨てる）。
	bool TreeGrowth_DrawWitherCard(ECS::cmp_TreeGrowth& tree, const TreeLifeSpans& s)
	{
		ImGui::PushID("wither");
		ImGui::Spacing();
		TreeGrowth_Swatch(tree.enableWither ? kTreeWitherColor : kTreeOffColor);
		ImGui::SeparatorText("枯れ木");

		const bool toggled = ImGui::Checkbox("枯れる", &tree.enableWither);
		if (!tree.enableWither)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("OFF: 最後の段階が満開のまま残ります。");
			if (tree.IsWitherStage(tree.editorSoloStage)) tree.editorSoloStage = -1;
			ImGui::PopID();
			return toggled;
		}

		if (tree.WitherUsable())
		{
			ImGui::SameLine();
			TreeGrowth_DrawStageActionButton(tree, s, s.count);
		}

		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 90.0f);
		ImGui::InputText("##witherModel", &tree.witherModelPath);
		ImGui::SameLine();
		if (ImGui::SmallButton("..."))
		{
			std::string picked;
			if (ECS::cmp_ModelRenderer::OpenModelFileDialog(picked))
			{
				tree.witherModelPath = ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(picked);
			}
		}
		ImGui::SameLine();
		ImGui::TextUnformatted("モデル");


		ImGui::SetNextItemWidth(TreeGrowth_HalfWidth() * 0.5f);
		ImGui::DragFloat("縮む秒数（実時間）", &tree.witherShrinkSeconds, 0.01f, 0.0f, 30.0f, "%.2f 秒");
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("枯れ木に変わってから、始まり → 終わりの大きさへ縮むまでの実時間。");
		TreeGrowth_EditScale("始まり", tree.witherStartScale);
		TreeGrowth_EditScale("終わり", tree.witherEndScale);
		ImGui::SetNextItemWidth(TreeGrowth_HalfWidth() * 0.5f);
		ImGui::Combo("縮み方", &tree.witherEaseMode, "線形\0滑らかな補間\0より滑らかな補間\0");
		ImGui::PopID();
		return toggled;
	}

	void TreeGrowth_SaveScale(Json& json, const char* key, const DirectX::XMFLOAT3& value)
	{
		json[key] = Json::array({ value.x, value.y, value.z });
	}

	void TreeGrowth_LoadScale(const Json& json, const char* key, DirectX::XMFLOAT3& value)
	{
		const auto it = json.find(key);
		if (it == json.end() || !it->is_array() || it->size() < 3) return;
		value.x = (*it)[0].get<float>();
		value.y = (*it)[1].get<float>();
		value.z = (*it)[2].get<float>();
	}
}

namespace
{
	// Play中に Inspector で変えた保存値。Entity の名前と index で、停止後の同じ木へ戻す。
	struct TreeGrowthPlayEdit
	{
		std::string name;
		uint32_t index = UINT32_MAX;
		Json data;
	};
	std::vector<TreeGrowthPlayEdit> g_treeGrowthPlayEdits;

	std::string TreeGrowth_EntityName(ECS::World& world, ECS::Entity entity)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return {};
		for (auto& obj : scene->GetECSGameObjects())
		{
			if (obj.IsValid() && obj.Handle() == entity) return obj.GetName();
		}
		return {};
	}
}

void ECS::cmp_TreeGrowth::RememberPlayEdit(World& world, Entity entity, const Json& data)
{
	const std::string name = TreeGrowth_EntityName(world, entity);
	for (auto& edit : g_treeGrowthPlayEdits)
	{
		if (edit.index == entity.index && edit.name == name)
		{
			edit.data = data;
			return;
		}
	}
	g_treeGrowthPlayEdits.push_back(TreeGrowthPlayEdit{ name, entity.index, data });
}

bool ECS::cmp_TreeGrowth::HasPendingPlayEdits()
{
	return !g_treeGrowthPlayEdits.empty();
}

bool ECS::cmp_TreeGrowth::TakePlayEdit(const std::string& name, uint32_t index, Json& outData)
{
	// 停止時の復元は Entity を作り直さないので index が一致する。作り直した時は名前だけで探す。
	auto take = [&](auto pred)
	{
		for (auto it = g_treeGrowthPlayEdits.begin(); it != g_treeGrowthPlayEdits.end(); ++it)
		{
			if (!pred(*it)) continue;
			outData = std::move(it->data);
			g_treeGrowthPlayEdits.erase(it);
			return true;
		}
		return false;
	};
	if (take([&](const TreeGrowthPlayEdit& e) { return e.index == index && e.name == name; })) return true;
	if (name.empty()) return false;
	return take([&](const TreeGrowthPlayEdit& e) { return e.name == name; });
}

void ECS::cmp_TreeGrowth::ClearPlayEdits()
{
	g_treeGrowthPlayEdits.clear();
}

void ECS::cmp_TreeGrowth::Sanitize()
{
	growthHours = TreeGrowth_Clamp(growthHours, 12.0f, 0.01f, 10000.0f);
	startDelayHours = TreeGrowth_Clamp(startDelayHours, 0.0f, 0.0f, 10000.0f);
	initialProgress = TreeGrowth_Clamp(initialProgress, 0.0f, 0.0f, 1.0f); // 未使用（旧データ用）
	sproutAtHours = TreeGrowth_Clamp(sproutAtHours, 0.0f, -10000.0f, 10000.0f);
	maxHourStepPerFrame = TreeGrowth_Clamp(maxHourStepPerFrame, 6.0f, 0.01f, 12.0f);
	maxOverflowHours = TreeGrowth_Clamp(maxOverflowHours, 240.0f, 0.0f, 24.0f * 60.0f); // 未使用（互換）
	clockRadiusPixels = TreeGrowth_Clamp(clockRadiusPixels, 40.0f, 8.0f, 200.0f);
	clockHeightOffset = TreeGrowth_Clamp(clockHeightOffset, 0.8f, -20.0f, 50.0f);
	clockMaxDistance = TreeGrowth_Clamp(clockMaxDistance, 45.0f, 1.0f, 1000.0f);
	clockMaxHeightAboveGround = TreeGrowth_Clamp(clockMaxHeightAboveGround, 2.4f, -1.0f, 100.0f);
	trunkColliderFromStage = std::clamp(trunkColliderFromStage, 0, kMaxStages - 1);
	trunkRadius = TreeGrowth_Clamp(trunkRadius, 0.65f, 0.01f, 50.0f);
	// 全長は丸み2つ分より短くできない。
	trunkHeight = TreeGrowth_Clamp(trunkHeight, 11.6f, trunkRadius * 2.0f, 500.0f);
	trunkBottom = TreeGrowth_Clamp(trunkBottom, -0.6f, -100.0f, 100.0f);
	easeMode = std::clamp(easeMode, 0, 2);

	TreeGrowth_SanitizeScale(seedScaleMultiplier, 0.1f);
	TreeGrowth_SanitizeScale(fullScaleMultiplier, 1.0f);
	TreeGrowth_SanitizeScale(shadeSeedScaleMultiplier, 0.1f);
	TreeGrowth_SanitizeScale(shadeFullScaleMultiplier, 1.0f);
	shadeAppearProgress = TreeGrowth_Clamp(shadeAppearProgress, 0.25f, 0.0f, 1.0f);

	stageCount = std::clamp(stageCount, 1, kMaxStages);
	// しきい値は昇順の想定。逆転していると段階が飛ぶので、前の値まで引き上げる。
	for (int i = 0; i < kMaxStages; ++i)
	{
		const size_t index = static_cast<size_t>(i);
		stageThresholds[index] = TreeGrowth_Clamp(stageThresholds[index], 0.0f, 0.0f, 1.0f);
		if (i > 0)
		{
			stageThresholds[index] =
				(std::max)(stageThresholds[index], stageThresholds[index - 1]);
		}
	}

	for (size_t i = 0; i < stageStartScale.size(); ++i)
	{
		TreeGrowth_SanitizeScale(stageStartScale[i], 1.0f);
		TreeGrowth_SanitizeScale(stageEndScale[i], 1.0f);
	}

	witherDelayHours = TreeGrowth_Clamp(witherDelayHours, 12.0f, 0.0f, 10000.0f);
	witherShrinkSeconds = TreeGrowth_Clamp(witherShrinkSeconds, 0.9f, 0.0f, 30.0f);
	stageTransition = std::clamp(stageTransition, 0, 1);
	popOutSeconds = TreeGrowth_Clamp(popOutSeconds, 0.28f, 0.02f, 5.0f);
	popInSeconds = TreeGrowth_Clamp(popInSeconds, 0.45f, 0.02f, 5.0f);
	popOvershoot = TreeGrowth_Clamp(popOvershoot, 0.12f, 0.0f, 0.6f);
	TreeGrowth_SanitizeScale(witherStartScale, 1.0f);
	TreeGrowth_SanitizeScale(witherEndScale, 0.15f);
	witherEaseMode = std::clamp(witherEaseMode, 0, 2);

	morphToSphereSeconds = TreeGrowth_Clamp(morphToSphereSeconds, 0.35f, 0.01f, 10.0f);
	morphFromSphereSeconds = TreeGrowth_Clamp(morphFromSphereSeconds, 0.45f, 0.01f, 10.0f);
	morphSphereRadiusMultiplier = TreeGrowth_Clamp(morphSphereRadiusMultiplier, 0.42f, 0.01f, 8.0f);
	morphEaseMode = std::clamp(morphEaseMode, 0, 2);
	morphSphereGroundLift = TreeGrowth_Clamp(morphSphereGroundLift, 0.6f, 0.0f, 1.0f);
	stageSource = std::clamp(stageSource, 0, 1);

	editorPreviewProgress = TreeGrowth_Clamp(editorPreviewProgress, 1.0f, 0.0f, 1.0f);
	// 枯れ木（最後の段階の次）も Solo で確認できる。
	if (editorSoloStage >= DisplayStageCount()) editorSoloStage = -1;
	if (editorSoloStage < -1) editorSoloStage = -1;

	if (!std::isfinite(runtimeAccumulatedHours)) runtimeAccumulatedHours = 0.0f;
	runtimeAccumulatedHours = std::clamp(runtimeAccumulatedHours, MinAccumulatedHours(), MaxAccumulatedHours());
	if (!std::isfinite(runtimePreviousHour)) runtimePreviousHour = 0.0f;
	runtimeProgress = TreeGrowth_Clamp(runtimeProgress, 0.0f, 0.0f, 1.0f);
	runtimeStage = std::clamp(runtimeStage, 0, kMaxStages - 1);
}

void ECS::cmp_TreeGrowth::ExposeToEditor()
{
	// ---- 構成 ----
	//   時間         : 段階ごとの時間の表（ここだけで入力。グラフは置かない）+ Play中の今
	//   見た目       : 段階の構成 + 段階ごとのカード（モデル / 大きさ / Solo）+ 枯れ木のカード
	//   全体の大きさ / 日陰 / 切り替え演出 / 時計UI / 時間の進み方（詳細）/ エディタ確認 / Runtime
	// 1つの値を編集できる場所は1か所だけにする。
	ImGui::Checkbox("有効", &enabled);
	TreeGrowth_DrawWarnings(*this);

	if (ImGui::CollapsingHeader("時間", ImGuiTreeNodeFlags_DefaultOpen))
	{
		TreeLifeSpans spans = TreeGrowth_GetLifeSpans(*this);
		if (TreeGrowth_DrawTimeTable(*this, spans))
		{
			TreeGrowth_SetLifeSpans(*this, spans);
			spans = TreeGrowth_GetLifeSpans(*this);
		}
		TreeGrowth_DrawNowBar(*this, spans);
	}

	if (ImGui::CollapsingHeader("見た目（段階ごと）", ImGuiTreeNodeFlags_DefaultOpen))
	{
		TreeGrowth_DrawStructure(*this);
		const TreeLifeSpans spans = TreeGrowth_GetLifeSpans(*this);
		for (int i = 0; i < spans.count; ++i)
		{
			TreeGrowth_DrawStageCard(*this, spans, i);
		}
		TreeGrowth_DrawWitherCard(*this, spans);
	}

	if (ImGui::CollapsingHeader("全体の大きさ（段階の大きさを指定しない時）"))
	{
		ImGui::Checkbox("成長に合わせて大きくする", &animateScale);
		TreeGrowth_EditScale("芽の倍率", seedScaleMultiplier);
		TreeGrowth_EditScale("満開の倍率", fullScaleMultiplier);
		ImGui::TextDisabled("Play開始時のTransform Scaleを満開の大きさとして、芽 → 満開の倍率を掛けます。");
		ImGui::TextDisabled("シーンには育ちきった状態で置いてください。");
		ImGui::TextDisabled("「この段階の大きさを指定する」がONの段階は、そちらが優先されます。");
	}

	if (ImGui::CollapsingHeader("日陰"))
	{
		ImGui::Checkbox("日陰Entityも育てる", &driveShadeEntity);
		if (!driveShadeEntity) ImGui::BeginDisabled();
		ImGui::InputText("日陰Entity名", &shadeEntityName);
		TreeGrowth_EditScale("芽の時の倍率", shadeSeedScaleMultiplier);
		TreeGrowth_EditScale("満開の倍率##shade", shadeFullScaleMultiplier);
		ImGui::SliderFloat("日陰になり始める成長度", &shadeAppearProgress, 0.0f, 1.0f, "%.3f");
		ImGui::Checkbox("枯れたら日陰も縮める", &witherShrinksShade);
		if (!driveShadeEntity) ImGui::EndDisabled();
		ImGui::TextDisabled("cmp_ShadowZone を持つEntity名を入れると、幹とは別のカーブで日陰が広がります。");
		ImGui::TextDisabled("「日陰になり始める成長度」に届くまで cmp_ShadowZone はOFFのままです。");
	}

	if (ImGui::CollapsingHeader("切り替え演出"))
	{
		ImGui::Checkbox("段階の切り替えを演出する", &morphOnStageChange);
		if (!morphOnStageChange) ImGui::BeginDisabled();
		ImGui::Combo("演出の種類", &stageTransition, "Pop（縮んで → 伸びる）\0Sphere（球を経由・旧方式）\0");
		if (UsesPopTransition())
		{
			ImGui::DragFloat("縮む秒数", &popOutSeconds, 0.01f, 0.02f, 5.0f, "%.2f 秒");
			ImGui::DragFloat("伸びる秒数", &popInSeconds, 0.01f, 0.02f, 5.0f, "%.2f 秒");
			ImGui::SliderFloat("弾み", &popOvershoot, 0.0f, 0.6f, "%.2f");
			ImGui::TextDisabled("今のモデルが足元へ縮みきった所で入れ替え、新しいモデルが少し弾んで伸びます。");
		}
		else
		{
			ImGui::Checkbox("モーフが無ければ追加する", &addMorphIfMissing);
			ImGui::DragFloat("球へ縮む秒数", &morphToSphereSeconds, 0.01f, 0.01f, 10.0f, "%.2f 秒");
			ImGui::DragFloat("球から戻る秒数", &morphFromSphereSeconds, 0.01f, 0.01f, 10.0f, "%.2f 秒");
			ImGui::DragFloat("球の半径", &morphSphereRadiusMultiplier, 0.01f, 0.01f, 8.0f, "x%.2f");
			ImGui::SliderFloat("球の浮き", &morphSphereGroundLift, 0.0f, 1.0f, "%.2f");
			ImGui::Checkbox("小さいほうの球に合わせる", &morphUseSmallerSphere);
			ImGui::Combo("モーフのカーブ", &morphEaseMode, "線形\0滑らかな補間\0正弦補間\0");
			ImGui::TextDisabled("旧段階の頂点を足元の球へ寄せて入れ替え、球から新段階の形へ戻します。");
		}
		if (!morphOnStageChange) ImGui::EndDisabled();
		ImGui::TextDisabled("OFF の時は、段階が変わった瞬間にそのまま入れ替わります。");
	}

	if (ImGui::CollapsingHeader("時計UI"))
	{
		ImGui::Checkbox("時計を出す", &showClockUi);
		if (!showClockUi) ImGui::BeginDisabled();
		ImGui::DragFloat("半径", &clockRadiusPixels, 0.5f, 8.0f, 200.0f, "%.0f px");
		ImGui::DragFloat("モデルの上からの高さ", &clockHeightOffset, 0.05f, -20.0f, 50.0f, "%.2f m");
		ImGui::DragFloat("出す最大距離", &clockMaxDistance, 0.5f, 1.0f, 1000.0f, "%.1f m");
		ImGui::DragFloat("地面からの高さの上限", &clockMaxHeightAboveGround, 0.05f, -1.0f, 100.0f, "%.2f m");
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("木が高く育っても、時計を根元からこの高さより上に出さない（見上げずに読めるように）。\n0以下で上限なし（モデルの上端 + 高さ）。");
		}
		if (!showClockUi) ImGui::EndDisabled();
		ImGui::TextDisabled("針=今の時刻 / 弧=次に変化するまで（満開後は超過分）/ 宝石=変化する時刻。");
		ImGui::TextDisabled("丸ごとの日数は下のバッジの数字。色は時期と日数で変わります。");
	}

	if (ImGui::CollapsingHeader("幹の当たり判定"))
	{
		ImGui::Checkbox("幹に当たり判定を付ける", &trunkCollider);
		if (!trunkCollider) ImGui::BeginDisabled();
		ImGui::SliderInt("この段階から", &trunkColliderFromStage, 0, StageCountSafe() - 1);
		ImGui::DragFloat("半径##trunk", &trunkRadius, 0.01f, 0.01f, 50.0f, "%.2f");
		ImGui::DragFloat("全長##trunk", &trunkHeight, 0.05f, trunkRadius * 2.0f, 500.0f, "%.2f");
		ImGui::DragFloat("下端の高さ##trunk", &trunkBottom, 0.05f, -100.0f, 100.0f, "%.2f");
		if (!trunkCollider) ImGui::EndDisabled();
		ImGui::TextDisabled("芽と枯れ木には付きません。Play中だけ、木の大きさに合わせたカプセルを出します。");
		ImGui::TextDisabled("値はモデルの単位（Scale 1 の時）。Physics Debug Wireframe で幹と重なるか確認できます。");
	}

	if (ImGui::CollapsingHeader("時間の進み方（詳細）"))
	{
		{
			// 段階の切り替わりは時間で決めているので、カーブを変えても各段階の時間がずれないようにする。
			const TreeStageHours stageHours = TreeGrowth_GetStageBoundaryHours(*this);
			if (ImGui::Combo("成長カーブ", &easeMode, "線形\0滑らかな補間\0より滑らかな補間\0"))
			{
				TreeGrowth_SetStageBoundaryHours(*this, stageHours);
			}
		}
		ImGui::TextDisabled("木の姿は時計の時刻だけで決まります。同じ時刻へ戻せば必ず同じ姿です。");
		ImGui::TextDisabled("（満開・枯れた後に進めた時間も貯めるので、何日も進めたら同じ日数ぶん戻すと元の姿）");
		ImGui::TextDisabled("「Play開始」はステージの時計が開始時刻に合った瞬間。加速・巻き戻しの量は捨てずにそのまま反映します。");
		ImGui::TextDisabled("保存値: Growth %.2f h / Wither Delay %.2f h / Start Delay %.2f h",
			growthHours, witherDelayHours, startDelayHours);
	}

	if (ImGui::CollapsingHeader("エディタ確認"))
	{
		ImGui::Checkbox("停止中も成長度を反映する", &previewInEditor);
		if (!previewInEditor) ImGui::BeginDisabled();
		ImGui::SliderFloat("確認する成長度", &editorPreviewProgress, 0.0f, 1.0f, "%.3f");
		if (!previewInEditor) ImGui::EndDisabled();
		ImGui::TextDisabled("ONの間だけEditorでも見た目を変えます。OFFへ戻すと置いたScaleへ戻します。");
		ImGui::TextDisabled("段階だけを確かめる時は、各段階のカードの「Solo」を使います（こちらより優先）。");
	}

	if (ImGui::CollapsingHeader("Runtime（デバッグ）"))
	{
		ImGui::Text("累積: %.2f時間 / 進捗: %.3f", runtimeAccumulatedHours, runtimeProgress);
		ImGui::Text("次の変化: %.2f時間 / 超過: %.2f時間", runtimeHoursToNextChange, runtimeOverflowHours);
		ImGui::Text("段階: %d / 表示中: %d / 遷移中: %d",
			runtimeStage, runtimeDisplayedStage, runtimeTransitionPhase);
		if (WitherUsable())
		{
			if (runtimeWitherT < 0.0f) ImGui::Text("Wither: まだ枯れていない（枯れ始め %.2f h）", WitherStartHours());
			else ImGui::Text("Wither: 枯れ木（縮み %.0f%%）", runtimeWitherShrink01 * 100.0f);
		}
	}
	if (!runtimeStatus.empty()) ImGui::TextDisabled("%s", runtimeStatus.c_str());
}

void ECS::cmp_TreeGrowth::SaveData(Json& json) const
{
	json["enabled"] = enabled;

	json["growthHours"] = growthHours;
	json["startDelayHours"] = startDelayHours;
	json["initialProgress"] = 0.0f; // 未使用（sproutAtHours へ移行済み）
	json["sproutAtHours"] = sproutAtHours;
	json["clampAtFull"] = clampAtFull;
	json["maxOverflowHours"] = maxOverflowHours;
	json["showClockUi"] = showClockUi;
	json["clockRadiusPixels"] = clockRadiusPixels;
	json["clockHeightOffset"] = clockHeightOffset;
	json["clockMaxDistance"] = clockMaxDistance;
	json["clockMaxHeightAboveGround"] = clockMaxHeightAboveGround;
	json["trunkCollider"] = trunkCollider;
	json["trunkColliderFromStage"] = trunkColliderFromStage;
	json["trunkRadius"] = trunkRadius;
	json["trunkHeight"] = trunkHeight;
	json["trunkBottom"] = trunkBottom;
	json["maxHourStepPerFrame"] = maxHourStepPerFrame;
	json["easeMode"] = easeMode;

	json["animateScale"] = animateScale;
	TreeGrowth_SaveScale(json, "seedScaleMultiplier", seedScaleMultiplier);
	TreeGrowth_SaveScale(json, "fullScaleMultiplier", fullScaleMultiplier);

	json["driveShadeEntity"] = driveShadeEntity;
	json["shadeEntityName"] = shadeEntityName;
	TreeGrowth_SaveScale(json, "shadeSeedScaleMultiplier", shadeSeedScaleMultiplier);
	TreeGrowth_SaveScale(json, "shadeFullScaleMultiplier", shadeFullScaleMultiplier);
	json["shadeAppearProgress"] = shadeAppearProgress;

	json["driveStageEntities"] = driveStageEntities;
	json["stageCount"] = stageCount;
	json["stageSource"] = stageSource;
	json["stageModelPaths"] = Json::array();
	json["stageEntityNames"] = Json::array();
	json["stageThresholds"] = Json::array();
	json["stageUseCustomScale"] = Json::array();
	json["stageStartScale"] = Json::array();
	json["stageEndScale"] = Json::array();
	for (int i = 0; i < kMaxStages; ++i)
	{
		const size_t index = static_cast<size_t>(i);
		json["stageModelPaths"].push_back(stageModelPaths[index]);
		json["stageEntityNames"].push_back(stageEntityNames[index]);
		json["stageThresholds"].push_back(stageThresholds[index]);
		json["stageUseCustomScale"].push_back(stageUseCustomScale[index]);
		const auto& s = stageStartScale[index];
		const auto& e = stageEndScale[index];
		json["stageStartScale"].push_back(Json::array({ s.x, s.y, s.z }));
		json["stageEndScale"].push_back(Json::array({ e.x, e.y, e.z }));
	}

	json["morphOnStageChange"] = morphOnStageChange;
	json["addMorphIfMissing"] = addMorphIfMissing;
	json["morphToSphereSeconds"] = morphToSphereSeconds;
	json["morphFromSphereSeconds"] = morphFromSphereSeconds;
	json["morphSphereRadiusMultiplier"] = morphSphereRadiusMultiplier;
	json["morphEaseMode"] = morphEaseMode;
	json["morphSphereGroundLift"] = morphSphereGroundLift;
	json["morphUseSmallerSphere"] = morphUseSmallerSphere;

	json["enableWither"] = enableWither;
	json["witherModelPath"] = witherModelPath;
	json["witherDelayHours"] = witherDelayHours;
	json["witherShrinkSeconds"] = witherShrinkSeconds;
	json["stageTransition"] = stageTransition;
	json["popOutSeconds"] = popOutSeconds;
	json["popInSeconds"] = popInSeconds;
	json["popOvershoot"] = popOvershoot;
	TreeGrowth_SaveScale(json, "witherStartScale", witherStartScale);
	TreeGrowth_SaveScale(json, "witherEndScale", witherEndScale);
	json["witherEaseMode"] = witherEaseMode;
	json["witherShrinksShade"] = witherShrinksShade;

	json["previewInEditor"] = previewInEditor;
	json["editorPreviewProgress"] = editorPreviewProgress;
}

namespace
{
	// 配列の要素を、型が合うものだけ読む (足りない分・型違いは今の値を残す)。
	template <class T, size_t N>
	void TreeGrowth_LoadArray(const Json& json, const char* key, std::array<T, N>& out)
	{
		const auto it = json.find(key);
		if (it == json.end() || !it->is_array()) return;
		const size_t count = (std::min)(it->size(), out.size());
		for (size_t i = 0; i < count; ++i)
		{
			const Json& v = (*it)[i];
			if constexpr (std::is_same_v<T, std::string>)
			{
				if (v.is_string()) out[i] = v.get<std::string>();
			}
			else if constexpr (std::is_same_v<T, bool>)
			{
				if (v.is_boolean()) out[i] = v.get<bool>();
			}
			else if constexpr (std::is_same_v<T, DirectX::XMFLOAT3>)
			{
				if (v.is_array() && v.size() >= 3) out[i] = { v[0].get<float>(), v[1].get<float>(), v[2].get<float>() };
			}
			else
			{
				if (v.is_number()) out[i] = v.get<T>();
			}
		}
	}
}

void ECS::cmp_TreeGrowth::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);

	growthHours = json.value("growthHours", growthHours);
	startDelayHours = json.value("startDelayHours", startDelayHours);
	initialProgress = json.value("initialProgress", initialProgress);
	// 芽が出る時刻。項目の無い古いデータは「Play開始時の成長度」から同じ開始状態になる時刻へ直す。
	if (const auto it = json.find("sproutAtHours"); it != json.end() && it->is_number())
	{
		sproutAtHours = it->get<float>();
	}
	else
	{
		sproutAtHours = -std::clamp(initialProgress, 0.0f, 1.0f) * (std::max)(growthHours, 0.0001f);
	}
	initialProgress = 0.0f;
	clampAtFull = json.value("clampAtFull", clampAtFull);
	maxOverflowHours = json.value("maxOverflowHours", maxOverflowHours);
	showClockUi = json.value("showClockUi", showClockUi);
	clockRadiusPixels = json.value("clockRadiusPixels", clockRadiusPixels);
	clockHeightOffset = json.value("clockHeightOffset", clockHeightOffset);
	clockMaxDistance = json.value("clockMaxDistance", clockMaxDistance);
	clockMaxHeightAboveGround = json.value("clockMaxHeightAboveGround", clockMaxHeightAboveGround);
	trunkCollider = json.value("trunkCollider", trunkCollider);
	trunkColliderFromStage = json.value("trunkColliderFromStage", trunkColliderFromStage);
	trunkRadius = json.value("trunkRadius", trunkRadius);
	trunkHeight = json.value("trunkHeight", trunkHeight);
	trunkBottom = json.value("trunkBottom", trunkBottom);
	maxHourStepPerFrame = json.value("maxHourStepPerFrame", maxHourStepPerFrame);
	easeMode = json.value("easeMode", easeMode);

	animateScale = json.value("animateScale", animateScale);
	TreeGrowth_LoadScale(json, "seedScaleMultiplier", seedScaleMultiplier);
	TreeGrowth_LoadScale(json, "fullScaleMultiplier", fullScaleMultiplier);

	driveShadeEntity = json.value("driveShadeEntity", driveShadeEntity);
	shadeEntityName = json.value("shadeEntityName", shadeEntityName);
	TreeGrowth_LoadScale(json, "shadeSeedScaleMultiplier", shadeSeedScaleMultiplier);
	TreeGrowth_LoadScale(json, "shadeFullScaleMultiplier", shadeFullScaleMultiplier);
	shadeAppearProgress = json.value("shadeAppearProgress", shadeAppearProgress);

	LoadStageSettings(json);

	previewInEditor = json.value("previewInEditor", previewInEditor);
	editorPreviewProgress = json.value("editorPreviewProgress", editorPreviewProgress);
	editorSoloStage = -1;
	editorCaptureStage = -1;
	ResetRuntimeState();
}

// 成長段階 (モデル / Entity の切り替え)・切り替え演出・枯れる設定。
void ECS::cmp_TreeGrowth::LoadStageSettings(const Json& json)
{
	driveStageEntities = json.value("driveStageEntities", driveStageEntities);
	stageCount = json.value("stageCount", stageCount);
	// stageSource の無い古いデータは、別Entityを切り替える旧方式として読む。
	stageSource = json.value("stageSource", static_cast<int>(StageSource::Entities));
	TreeGrowth_LoadArray(json, "stageModelPaths", stageModelPaths);
	TreeGrowth_LoadArray(json, "stageEntityNames", stageEntityNames);
	TreeGrowth_LoadArray(json, "stageThresholds", stageThresholds);
	TreeGrowth_LoadArray(json, "stageUseCustomScale", stageUseCustomScale);
	TreeGrowth_LoadArray(json, "stageStartScale", stageStartScale);
	TreeGrowth_LoadArray(json, "stageEndScale", stageEndScale);

	morphOnStageChange = json.value("morphOnStageChange", morphOnStageChange);
	addMorphIfMissing = json.value("addMorphIfMissing", addMorphIfMissing);
	morphToSphereSeconds = json.value("morphToSphereSeconds", morphToSphereSeconds);
	morphFromSphereSeconds = json.value("morphFromSphereSeconds", morphFromSphereSeconds);
	morphSphereRadiusMultiplier = json.value("morphSphereRadiusMultiplier", morphSphereRadiusMultiplier);
	morphEaseMode = json.value("morphEaseMode", morphEaseMode);
	morphSphereGroundLift = json.value("morphSphereGroundLift", morphSphereGroundLift);
	morphUseSmallerSphere = json.value("morphUseSmallerSphere", morphUseSmallerSphere);

	enableWither = json.value("enableWither", false);
	witherModelPath = json.value("witherModelPath", witherModelPath);
	witherDelayHours = json.value("witherDelayHours", witherDelayHours);
	witherShrinkSeconds = json.value("witherShrinkSeconds", witherShrinkSeconds);
	// 項目の無い古いデータも Pop で切り替える（球を経由するといびつな形が見えるため）。
	stageTransition = json.value("stageTransition", static_cast<int>(StageTransition::Pop));
	popOutSeconds = json.value("popOutSeconds", popOutSeconds);
	popInSeconds = json.value("popInSeconds", popInSeconds);
	popOvershoot = json.value("popOvershoot", popOvershoot);
	TreeGrowth_LoadScale(json, "witherStartScale", witherStartScale);
	TreeGrowth_LoadScale(json, "witherEndScale", witherEndScale);
	witherEaseMode = json.value("witherEaseMode", witherEaseMode);
	witherShrinksShade = json.value("witherShrinksShade", witherShrinksShade);
}

// 実行時の状態はシーンに保存しない。読み込み直後は必ず未初期化から始める。
void ECS::cmp_TreeGrowth::ResetRuntimeState()
{
	runtimeInitialized = false;
	runtimeAccumulatedHours = 0.0f;
	runtimePreviousHour = 0.0f;
	runtimeHasPreviousHour = false;
	runtimeProgress = 0.0f;
	runtimeStage = 0;
	runtimeReachedFull = false;
	runtimeBaseScaleCaptured = false;
	runtimeShadeBaseScaleCaptured = false;
	runtimeShadeZoneCaptured = false;
	runtimeStageBaseScaleCaptured.fill(false);
	for (auto& model : runtimeStageModels) model.reset();
	runtimeWitherModel.reset();
	runtimeWitherT = -1.0f;
	runtimeWitherShrink01 = 0.0f;
	runtimeTransitionScale = 1.0f;
	runtimeTransitionTimer = 0.0f;
	runtimeLastSwapStage = -1;
	runtimeOriginalModelCaptured = false;
	runtimeOriginalModelPath.clear();
	runtimeDisplayedStage = -1;
	runtimeTransitionTarget = -1;
	runtimeTransitionPhase = static_cast<int>(TransitionPhase::None);
	runtimeEditorPreviewApplied = false;
	// 子Entityそのものは sys_TreeGrowth が控えていて、Editorへ戻った時に消す。
	runtimeTrunkEntity = {};
	runtimeStatus.clear();
	runtimeClockReady = false;
	runtimeClockAnchorSmoothedValid = false;
}

namespace HRGen_cmp_TreeGrowth
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_TreeGrowth);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1009;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<ECS::cmp_TreeGrowth>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}
		if (!world.Has<ECS::cmp_TreeGrowth>(entity))
		{
			world.Emplace<ECS::cmp_TreeGrowth>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<ECS::cmp_TreeGrowth>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		auto* component = world.Get<ECS::cmp_TreeGrowth>(entity);
		if (!component) return;

		// Play中に Inspector で保存値を変えたら控えておき、停止後に書き戻す（sys_TreeGrowth::EditorPreview）。
		// 実行時の状態（runtime*）は SaveData に入らないので、ゲームの進行では控えが作られない。
		const bool play = EditorRuntimeState::IsPlayMode();
		Json before;
		if (play) component->SaveData(before);
		component->ExposeToEditor();
		if (play)
		{
			Json after;
			component->SaveData(after);
			if (after != before) ECS::cmp_TreeGrowth::RememberPlayEdit(world, entity, after);
		}
	}

	static bool SaveMain(ECS::World& world, ECS::Entity entity, Json& out)
	{
		auto* component = world.Get<ECS::cmp_TreeGrowth>(entity);
		if (!component) return false;
		component->SaveData(out);
		return true;
	}

	static void Load(ECS::World& world, ECS::Entity entity, const Json& in)
	{
		auto* component = world.Get<ECS::cmp_TreeGrowth>(entity);
		if (!component) component = world.Emplace<ECS::cmp_TreeGrowth>(entity);
		if (component) component->LoadData(in);
	}

	static ECS::cmp_TreeGrowth* FindTree(Debug::NodeGraph::FunctionContext& context)
	{
		return context.world ? context.world->Get<ECS::cmp_TreeGrowth>(context.entity) : nullptr;
	}

	static void ConfigureReset(Debug::NodeGraph::NodeGraphNode& node) { node.title = "Reset Tree Growth"; }
	static void ConfigureFull(Debug::NodeGraph::NodeGraphNode& node) { node.title = "Set Tree Fully Grown"; }

	static void ExecuteReset(Debug::NodeGraph::FunctionContext& context)
	{
		auto* tree = FindTree(context);
		if (!tree)
		{
			context.continueExecution = false;
			return;
		}
		tree->runtimeAccumulatedHours = 0.0f;
		tree->runtimeReachedFull = false;
	}

	static void ExecuteFull(Debug::NodeGraph::FunctionContext& context)
	{
		auto* tree = FindTree(context);
		if (!tree)
		{
			context.continueExecution = false;
			return;
		}
		tree->SetProgress(1.0f);
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		registry.RegisterRaw(
			"TreeGrowth.Reset",
			"Reset Tree Growth",
			"Gimmick / Tree Growth",
			"木の成長を芽の状態へ戻します。累計時間を0にするだけなので、そこからまた時間で育ちます。",
			100, ownerId, &ConfigureReset, nullptr, &ExecuteReset, nullptr, kTypeKey);
		registry.RegisterRaw(
			"TreeGrowth.SetFull",
			"Set Tree Fully Grown",
			"Gimmick / Tree Growth",
			"木を満開の状態にします。演出やデバッグから一気に育てたい時に使います。",
			110, ownerId, &ConfigureFull, nullptr, &ExecuteFull, nullptr, kTypeKey);
	}
}

void Register_cmp_TreeGrowth(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_TreeGrowth,
		HRGen_cmp_TreeGrowth::kCategory,
		HRGen_cmp_TreeGrowth::kOrder,
		&HRGen_cmp_TreeGrowth::Has,
		&HRGen_cmp_TreeGrowth::Add,
		&HRGen_cmp_TreeGrowth::Remove,
		&HRGen_cmp_TreeGrowth::Draw);

	// ECS名前空間のComponentは FACTORY_AUTO マクロが型名を解決できないため、
	// cmp_SunBurnUI と同じく Save/Load を明示して登録する。
	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_TreeGrowth::kTypeKey,
		HRGen_cmp_TreeGrowth::kOrder,
		ownerId,
		&HRGen_cmp_TreeGrowth::Has,
		&HRGen_cmp_TreeGrowth::Add,
		&HRGen_cmp_TreeGrowth::SaveMain,
		&HRGen_cmp_TreeGrowth::Load);

	HRGen_cmp_TreeGrowth::RegisterNodeGraphFunctions(ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_TreeGrowth::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_TreeGrowth::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
