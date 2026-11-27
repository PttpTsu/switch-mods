#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>
#include <initializer_list>
#include <utility>

// Phase 1: classification is a UI convenience, not authoritative game metadata.
namespace za_bag {
inline constexpr int kMaxId = 2634; // Only index within upstream's declared names array.
inline constexpr const char* categories[] = {"全部 / All", "精灵球 / Balls", "药品 / Medicine", "树果 / Berries", "技能机 / TMs", "进化 / Evolution", "超级石 / Mega Stones", "重要道具 / Key items", "其他 / Other"};
inline std::string upper_ascii(std::string s) {
    for (auto& c : s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return s;
}
inline bool has(std::string_view value, std::initializer_list<std::string_view> terms) {
    for (auto term : terms) if (value.find(term) != std::string_view::npos) return true;
    return false;
}
inline int classify(std::string_view label, std::string internal) {
    internal = upper_ascii(internal);
    if (has(label,{"精灵球","大师球","高级球","超级球","纪念球","捕网球","巢穴球","潜水球","豪华球","治愈球","先机球","重复球","计时球","黑暗球","速度球","等级球","诱饵球","沉重球","甜蜜球","友友球","月亮球","梦境球","究极球","奇异球"}) || has(internal,{"BOORU","POKEBALL"})) return 1;
    if (has(label,{"伤药","满药","活力","解毒药","解麻药","解眠药","解冻药","灼伤药","万灵药","PP","糖果","营养饮料","好伤药","全复药"}) || has(internal,{"KIZUGUSURI","KAIHUKU","GENKI","FUSHIGINAAME"})) return 2;
    if (has(label,{"树果","樱子果","零余果","桃桃果","莓莓果","利木果","苹野果","橙橙果","柿仔果","木子果","文柚果","勿花果","异奇果","芒芒果","乐芭果","芭亚果","蔓莓果","墨莓果","蕉香果","西梨果","凰梨果","榴石果","藻根果","比巴果","哈密果","萄葡果","茄番果","玉黍果","岳竹果","茸丹果","檬柠果","刺耳果","大比鸟果","巧可果","千香果","烛木果","罗子果","番荔果","莲蒲果","通通果","福禄果","扁樱果","草蚕果","佛柑果","莓榴果","抗龙果","刺角果","腰木果","棱瓜果","洛玫果","沙鳞果","龙睛果","杏仔果","枝荔果","龙火果","谜芝果","星桃果","奇秘果","释陀果","嘉珍果","雾莲果","亚开果","香罗果"}) || has(internal,{"NOMI","KINOMI"})) return 3;
    if (has(label,{"招式学习器","技能机","招式机"}) || has(internal,{"WAZAMASIN","WAZAMACHINE"})) return 4;
    if (has(label,{"进化石","超级石","超级进化石","Mega 石"}) || has(internal,{"MEGASTONE","MEGA_STONE"})) {
        if (has(label,{"火之石","水之石","雷之石","叶之石","月之石","日之石","光之石","暗之石","觉醒之石","冰之石"})) return 5;
        return 6;
    }
    if (has(label,{"火之石","水之石","雷之石","叶之石","月之石","日之石","光之石","暗之石","觉醒之石","冰之石","金属膜","王者之证","龙之鳞片","锐利之爪","锐利之牙","灵界之布","护具","电力增幅器","熔岩增幅器","升级数据","可疑补丁","联系绳","甜甜苹果","酸酸苹果","铠甲"})) return 5;
    if (has(label,{"钥匙","许可证","通行证","护符","手册"}) || has(internal,{"KEYITEM","KEY_ITEM"})) return 7;
    return 8;
}
struct Entry { int id; std::string internal, name; int category; };
inline bool matches(const Entry& e, std::string query, int category) {
    if (category && e.category != category) return false;
    if (query.empty()) return true;
    if (std::all_of(query.begin(),query.end(),[](char c){return c>='0'&&c<='9';})) return std::to_string(e.id)==query;
    return upper_ascii(e.name).find(upper_ascii(query))!=std::string::npos || upper_ascii(e.internal).find(upper_ascii(query))!=std::string::npos;
}
inline int bounded_quantity(int value) { return std::clamp(value,1,999); }
inline bool valid_id(int id) { return id>=1 && id<=kMaxId; }
inline bool usable_name(std::string_view name) {
    return !name.empty() && name.size() <= 512 && !has(name,{"ITEMNAME_","[null]","[INVALID", "<null>","DUMMY","ダミー","未使用"});
}
}
