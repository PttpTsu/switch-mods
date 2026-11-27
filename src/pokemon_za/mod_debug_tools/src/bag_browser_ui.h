#pragma once
#include "bag_browser.h"
#include "imgui.h"

namespace za_bag {
// Caller provides the original game's lookup and AddItem routines. No new hooks.
template<class Lookup, class Apply>
void render_browser(Lookup lookup, Apply apply) {
    static std::vector<Entry> entries;
    static int cursor=0, category=0, selected=-1, qty=1;
    static char query[128]{};
    static bool scanning=false;
    ImGui::TextWrapped("先进入可自由操作的游戏场景，再加载物品列表。分类仅供参考。");
    if (ImGui::Button(cursor == 0 ? "加载物品 / Load" : "刷新 / Refresh")) {
        entries.clear(); cursor=1; selected=-1; scanning=true;
    }
    if (scanning) {
        // Small batches, and only when Bag is expanded. No startup scan.
        for (int n=0; n<8 && cursor<=kMaxId; ++n,++cursor) {
            Entry e{cursor,{},{},8};
            if (!lookup(e) || !usable_name(e.name)) continue;
            e.category=classify(e.name,e.internal);
            entries.push_back(std::move(e));
        }
        if (cursor>kMaxId) scanning=false;
    }
    if (cursor==0) return;
    ImGui::Text("%d / %d | %d items",std::min(cursor-1,kMaxId),kMaxId,(int)entries.size());
    if (scanning) { ImGui::SameLine(); if (ImGui::Button("暂停 / Pause")) scanning=false; }
    else if (cursor<=kMaxId) { ImGui::SameLine(); if (ImGui::Button("继续 / Resume")) scanning=true; }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##bag_search","搜索名称 / name / ID",query,sizeof(query))) selected=-1;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##bag_category",&category,categories,(int)(sizeof(categories)/sizeof(categories[0])))) selected=-1;
    std::vector<const Entry*> shown;
    for (const auto& e:entries) if (matches(e,query,category)) shown.push_back(&e);
    ImGui::Text("%d results",(int)shown.size());
    if (ImGui::BeginChild("##bag_list",ImVec2(0,180),ImGuiChildFlags_Borders)) {
        ImGuiListClipper clip;
        clip.Begin((int)shown.size());
        while (clip.Step()) for (int i=clip.DisplayStart;i<clip.DisplayEnd;++i) {
            const auto& e=*shown[i];
            ImGui::PushID(e.id);
            if (ImGui::Selectable(e.name.c_str(),selected==e.id)) selected=e.id;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    const Entry* item=nullptr;
    for (const auto* e:shown) if (e->id==selected) { item=e; break; }
    if (item) ImGui::TextWrapped("%s (ID %d)",item->name.c_str(),item->id);
    else ImGui::TextUnformatted("请选择物品 / Select item");
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt("数量 / Qty",&qty,1,10);
    qty=bounded_quantity(qty);
    if (ImGui::Button("1##qty")) qty=1;
    ImGui::SameLine(); if (ImGui::Button("10##qty")) qty=10;
    ImGui::SameLine(); if (ImGui::Button("100##qty")) qty=100;
    ImGui::BeginDisabled(!item || !valid_id(selected));
    if (ImGui::Button("添加 / Add") && item && valid_id(item->id)) apply(item->id,qty);
    ImGui::SameLine();
    if (ImGui::Button("移除 / Remove") && item && valid_id(item->id)) apply(item->id,-qty);
    ImGui::EndDisabled();
    ImGui::TextWrapped("实验版：不显示未验证的 DLC ID 2635-2684。重要道具请谨慎修改。");
}
}
