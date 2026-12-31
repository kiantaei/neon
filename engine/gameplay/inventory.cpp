#include "gameplay/inventory.h"
#include "core/platform/fs.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_set>
namespace neon {
namespace gameplay {
namespace {
std::string trim(const std::string& s) {
    usize a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r')) ++a;
    usize b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}
std::string flag_or(const FlagMap& flags, const std::string& key, const std::string& def) {
    const auto it = flags.find(key);
    return it == flags.end() ? def : it->second;
}
bool parse_number(const std::string& s, double& out) {
    const std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    out = std::strtod(t.c_str(), &end);
    return end != nullptr && *end == '\0';
}
bool eval_compare(const std::string& cur, const std::string& op, const std::string& expect) {
    double a = 0.0, b = 0.0;
    if (parse_number(cur, a) && parse_number(expect, b)) {
        if (op == "!=") return std::fabs(a - b) > 1e-9;
        if (op == "<") return a < b;
        if (op == "<=") return a <= b;
        if (op == ">") return a > b;
        if (op == ">=") return a >= b;
        return std::fabs(a - b) < 1e-9;
    }
    if (op == "!=") return cur != expect;
    if (op == "<") return cur < expect;
    if (op == "<=") return cur <= expect;
    if (op == ">") return cur > expect;
    if (op == ">=") return cur >= expect;
    return cur == expect;
}
} // namespace

std::string rarity_color(const std::string& rarity) {
    if (rarity == "uncommon") return "#7bd88f";
    if (rarity == "rare") return "#6db3f2";
    if (rarity == "epic") return "#c792ea";
    if (rarity == "legendary") return "#ffb84d";
    return "#9aa3ad";
}

// ----------------------------------------------------------------------- Item
std::string Item::display_color() const {
    return color.empty() ? rarity_color(rarity) : color;
}
json::Value Item::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["icon"] = json::Value(icon);
    o["color"] = json::Value(color);
    o["rarity"] = json::Value(rarity);
    o["description"] = json::Value(description);
    o["kind"] = json::Value(kind);
    o["buy_price"] = json::Value(buy_price);
    o["sell_price"] = json::Value(sell_price);
    o["stackable"] = json::Value(stackable);
    o["max_stack"] = json::Value(max_stack);
    o["equip_slot"] = json::Value(equip_slot);
    o["attack"] = json::Value(attack);
    o["defense"] = json::Value(defense);
    o["sets_flag"] = json::Value(sets_flag);
    return o;
}
Item Item::from_json(const json::Value& v) {
    Item it;
    if (!v.is_object()) return it;
    it.id = v["id"].as_string();
    it.name = v["name"].as_string();
    it.icon = v["icon"].as_string();
    it.color = v["color"].as_string();
    it.rarity = v["rarity"].as_string().empty() ? "common" : v["rarity"].as_string();
    it.description = v["description"].as_string();
    it.kind = v["kind"].as_string().empty() ? "misc" : v["kind"].as_string();
    it.buy_price = v["buy_price"].as_number(0.0);
    it.sell_price = v["sell_price"].as_number(0.0);
    it.stackable = v["stackable"].as_bool(false);
    it.max_stack = v["max_stack"].as_number(1.0);
    it.equip_slot = v["equip_slot"].as_string().empty() ? "none" : v["equip_slot"].as_string();
    it.attack = v["attack"].as_number(0.0);
    it.defense = v["defense"].as_number(0.0);
    it.sets_flag = v["sets_flag"].as_string();
    return it;
}
// ----------------------------------------------------------------------- Shop
bool Shop::is_open(const FlagMap& flags) const {
    if (trim(requires_flag).empty()) return true;
    return eval_compare(flag_or(flags, requires_flag, ""), requires_op, requires_value);
}
json::Value Shop::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["npc_id"] = json::Value(npc_id);
    o["markup"] = json::Value(markup);
    o["sell_rate"] = json::Value(sell_rate);
    o["requires_flag"] = json::Value(requires_flag);
    o["requires_op"] = json::Value(requires_op);
    o["requires_value"] = json::Value(requires_value);
    json::Value sa(json::Type::Array);
    for (const auto& st : stock) {
        json::Value x(json::Type::Object);
        x["item"] = json::Value(st.item);
        x["stock"] = json::Value(st.stock);
        sa.push_back(std::move(x));
    }
    o["stock"] = std::move(sa);
    return o;
}
Shop Shop::from_json(const json::Value& v) {
    Shop sh;
    if (!v.is_object()) return sh;
    sh.id = v["id"].as_string();
    sh.name = v["name"].as_string();
    sh.npc_id = v["npc_id"].as_string();
    sh.markup = v["markup"].as_number(1.0);
    sh.sell_rate = v["sell_rate"].as_number(0.5);
    sh.requires_flag = v["requires_flag"].as_string();
    sh.requires_op = v["requires_op"].as_string().empty() ? "==" : v["requires_op"].as_string();
    sh.requires_value = v["requires_value"].as_string();
    const auto& sa = v["stock"];
    if (sa.is_array()) {
        for (usize i = 0; i < sa.size(); ++i) {
            sh.stock.push_back(ShopStock{sa[i]["item"].as_string(), sa[i]["stock"].as_number(-1.0)});
        }
    }
    return sh;
}
// --------------------------------------------------------------------- Recipe
json::Value Recipe::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["result"] = json::Value(result);
    o["result_count"] = json::Value(result_count);
    json::Value ia(json::Type::Array);
    for (const auto& i : ingredients) {
        json::Value x(json::Type::Object);
        x["item"] = json::Value(i.item);
        x["count"] = json::Value(i.count);
        ia.push_back(std::move(x));
    }
    o["ingredients"] = std::move(ia);
    o["station_flag"] = json::Value(station_flag);
    o["craft_time"] = json::Value(craft_time);
    return o;
}
Recipe Recipe::from_json(const json::Value& v) {
    Recipe r;
    if (!v.is_object()) return r;
    r.id = v["id"].as_string();
    r.result = v["result"].as_string();
    r.result_count = v["result_count"].as_number(1.0);
    const auto& ia = v["ingredients"];
    if (ia.is_array()) {
        for (usize i = 0; i < ia.size(); ++i) {
            r.ingredients.push_back(Ingredient{ia[i]["item"].as_string(), ia[i]["count"].as_number(1.0)});
        }
    }
    r.station_flag = v["station_flag"].as_string();
    r.craft_time = v["craft_time"].as_number(0.0);
    return r;
}
// ---------------------------------------------------------- InventoryConfig
const Item* InventoryConfig::item(const std::string& iid) const {
    for (const auto& i : items) if (i.id == iid) return &i;
    return nullptr;
}
const Shop* InventoryConfig::shop(const std::string& sid) const {
    for (const auto& s : shops) if (s.id == sid) return &s;
    return nullptr;
}
std::vector<std::string> InventoryConfig::validate() const {
    std::vector<std::string> issues;
    static const char* rarities[] = {"common", "uncommon", "rare", "epic", "legendary"};
    static const char* slots[] = {"none", "weapon", "shield", "helmet", "armor", "boots", "amulet", "ring"};
    std::unordered_set<std::string> seen;
    for (const auto& i : items) {
        if (i.id.empty()) issues.push_back("error: item without an id");
        else if (!seen.insert(i.id).second) issues.push_back("error: duplicate item id '" + i.id + "'");
        bool rok = false;
        for (const char* r : rarities) if (i.rarity == r) rok = true;
        if (!rok) issues.push_back("warning: item '" + i.id + "' has unknown rarity '" + i.rarity + "'");
        bool sok = false;
        for (const char* s : slots) if (i.equip_slot == s) sok = true;
        if (!sok) issues.push_back("warning: item '" + i.id + "' has unknown equip slot '" + i.equip_slot + "'");
    }
    for (const auto& sh : shops) {
        for (const auto& st : sh.stock) {
            if (!item(st.item)) issues.push_back("warning: shop '" + sh.id + "' stocks unknown item '" + st.item + "'");
        }
    }
    for (const auto& r : recipes) {
        if (!item(r.result)) issues.push_back("warning: recipe '" + r.id + "' result '" + r.result + "' is not in the catalog");
        for (const auto& ing : r.ingredients) {
            if (!item(ing.item)) issues.push_back("warning: recipe '" + r.id + "' needs unknown item '" + ing.item + "'");
        }
    }
    return issues;
}
bool InventoryConfig::has_errors() const {
    for (const auto& i : validate()) if (i.rfind("error:", 0) == 0) return true;
    return false;
}
json::Value InventoryConfig::shop_shelf(const std::string& shop_id, const FlagMap& flags) const {
    json::Value o(json::Type::Object);
    const Shop* sh = shop(shop_id);
    if (!sh) {
        o["error"] = json::Value("unknown shop '" + shop_id + "'");
        return o;
    }
    o["shop"] = json::Value(sh->id);
    o["name"] = json::Value(sh->name);
    o["npc_id"] = json::Value(sh->npc_id);
    o["open"] = json::Value(sh->is_open(flags));
    o["markup"] = json::Value(sh->markup);
    o["sell_rate"] = json::Value(sh->sell_rate);
    json::Value ia(json::Type::Array);
    for (const auto& st : sh->stock) {
        const Item* it = item(st.item);
        if (!it) continue;
        json::Value x(json::Type::Object);
        x["id"] = json::Value(it->id);
        x["name"] = json::Value(it->name);
        x["icon"] = json::Value(it->icon);
        x["rarity"] = json::Value(it->rarity);
        x["color"] = json::Value(it->display_color());
        x["kind"] = json::Value(it->kind);
        x["equip_slot"] = json::Value(it->equip_slot);
        x["attack"] = json::Value(it->attack);
        x["defense"] = json::Value(it->defense);
        x["price"] = json::Value(std::round(it->buy_price * sh->markup));
        x["sell_value"] = json::Value(std::round(it->sell_price * sh->sell_rate));
        x["stock"] = json::Value(st.stock);
        x["description"] = json::Value(it->description);
        ia.push_back(std::move(x));
    }
    o["items"] = std::move(ia);
    return o;
}
json::Value InventoryConfig::craft_check(const std::string& recipe_id, const CountMap& inventory,
                                         const FlagMap& flags) const {
    json::Value o(json::Type::Object);
    const Recipe* r = nullptr;
    for (const auto& x : recipes) if (x.id == recipe_id) r = &x;
    if (!r) {
        o["error"] = json::Value("unknown recipe '" + recipe_id + "'");
        return o;
    }
    const bool station_ok = r->station_flag.empty() || flag_or(flags, r->station_flag, "") == "true";
    json::Value ma(json::Type::Array);
    for (const auto& ing : r->ingredients) {
        const auto it = inventory.find(ing.item);
        const double have = it == inventory.end() ? 0.0 : it->second;
        if (have < ing.count) {
            json::Value x(json::Type::Object);
            x["item"] = json::Value(ing.item);
            x["need"] = json::Value(ing.count);
            x["have"] = json::Value(have);
            ma.push_back(std::move(x));
        }
    }
    const bool can = station_ok && ma.size() == 0;
    o["recipe"] = json::Value(r->id);
    o["result"] = json::Value(r->result);
    o["result_count"] = json::Value(r->result_count);
    o["can_craft"] = json::Value(can);
    o["station_ok"] = json::Value(station_ok);
    o["station_flag"] = json::Value(r->station_flag);
    o["craft_time"] = json::Value(r->craft_time);
    o["missing"] = std::move(ma);
    json::Value ia(json::Type::Array);
    for (const auto& i : r->ingredients) {
        json::Value x(json::Type::Object);
        x["item"] = json::Value(i.item);
        x["count"] = json::Value(i.count);
        ia.push_back(std::move(x));
    }
    o["ingredients"] = std::move(ia);
    return o;
}
json::Value InventoryConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.inventory.v1");
    o["id"] = json::Value(id);
    json::Value ia(json::Type::Array);
    for (const auto& i : items) ia.push_back(i.to_json());
    o["items"] = std::move(ia);
    json::Value sa(json::Type::Array);
    for (const auto& s : shops) sa.push_back(s.to_json());
    o["shops"] = std::move(sa);
    json::Value ra(json::Type::Array);
    for (const auto& r : recipes) ra.push_back(r.to_json());
    o["recipes"] = std::move(ra);
    o["grid_columns"] = json::Value(grid_columns);
    o["grid_rows"] = json::Value(grid_rows);
    o["gold_flag"] = json::Value(gold_flag);
    o["starting_gold"] = json::Value(starting_gold);
    o["show_rarity_colors"] = json::Value(show_rarity_colors);
    o["show_item_names"] = json::Value(show_item_names);
    o["confirm_sell_rare"] = json::Value(confirm_sell_rare);
    return o;
}
bool InventoryConfig::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "inventory config must be a JSON object";
        return false;
    }
    *this = InventoryConfig();
    const std::string idv = v["id"].as_string();
    if (!idv.empty()) id = idv;
    const auto& ia = v["items"];
    if (ia.is_array()) for (usize i = 0; i < ia.size(); ++i) items.push_back(Item::from_json(ia[i]));
    const auto& sa = v["shops"];
    if (sa.is_array()) for (usize i = 0; i < sa.size(); ++i) shops.push_back(Shop::from_json(sa[i]));
    const auto& ra = v["recipes"];
    if (ra.is_array()) for (usize i = 0; i < ra.size(); ++i) recipes.push_back(Recipe::from_json(ra[i]));
    grid_columns = v["grid_columns"].as_number(6.0);
    grid_rows = v["grid_rows"].as_number(4.0);
    if (!v["gold_flag"].as_string().empty()) gold_flag = v["gold_flag"].as_string();
    starting_gold = v["starting_gold"].as_number(50.0);
    show_rarity_colors = v["show_rarity_colors"].as_bool(true);
    show_item_names = v["show_item_names"].as_bool(true);
    confirm_sell_rare = v["confirm_sell_rare"].as_bool(true);
    return true;
}
bool InventoryConfig::save(const std::string& path) const {
    return fs::write_file(path, json::stringify(to_json(), 2) + "\n");
}
bool InventoryConfig::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read " + path;
        return false;
    }
    return from_json(json::parse(text), error);
}
namespace {
Item mk_item(const char* id, const char* name, const char* icon, const char* rarity, const char* kind,
             double buy, double sell, const char* slot, double atk, double def, const char* desc) {
    Item it;
    it.id = id;
    it.name = name;
    it.icon = icon;
    it.rarity = rarity;
    it.description = desc;
    it.kind = kind;
    it.buy_price = buy;
    it.sell_price = sell;
    it.stackable = std::string(kind) != "weapon" && std::string(slot) == "none";
    it.max_stack = std::string(kind) == "weapon" ? 1.0 : 99.0;
    it.equip_slot = slot;
    it.attack = atk;
    it.defense = def;
    return it;
}
} // namespace
InventoryConfig InventoryConfig::make_preset(const std::string& /*name*/) {
    InventoryConfig c;
    c.items.push_back(mk_item("rusty_sword", "Rusty Sword", "\xE2\x9A\x94", "common", "weapon", 40, 12, "weapon", 8, 0, "An old but honest blade."));
    c.items.push_back(mk_item("oak_shield", "Oak Shield", "\xE2\x9B\xA8", "uncommon", "armor", 90, 30, "shield", 0, 6, "Sturdy oak, iron rim."));
    c.items.push_back(mk_item("health_potion", "Health Potion", "\xF0\x9F\xA7\xAA", "common", "consumable", 25, 8, "none", 0, 0, "Restores 40 health."));
    c.items.push_back(mk_item("mana_potion", "Mana Potion", "\xF0\x9F\x94\xB7", "common", "consumable", 30, 10, "none", 0, 0, "Restores 30 mana."));
    c.items.push_back(mk_item("rat_tail", "Rat Tail", "\xF0\x9F\x90\x80", "common", "material", 5, 2, "none", 0, 0, "Quest material from the cellar."));
    c.items.push_back(mk_item("herb", "Moon Herb", "\xF0\x9F\x8C\xBF", "uncommon", "material", 15, 5, "none", 0, 0, "Glows faintly at night."));
    c.items.push_back(mk_item("antidote", "Rat Antidote", "\xF0\x9F\x8D\xB6", "rare", "consumable", 120, 40, "none", 0, 0, "Cures rat poison."));
    c.items.push_back(mk_item("knight_blade", "Knight Blade", "\xF0\x9F\x97\xA1", "epic", "weapon", 450, 150, "weapon", 26, 0, "Forged for the royal guard."));
    c.items.push_back(mk_item("dragonscale_armor", "Dragonscale Armor", "\xF0\x9F\x90\x89", "legendary", "armor", 1200, 400, "armor", 0, 18, "Scales from an ancient dragon."));
    c.items.push_back(mk_item("cellar_key", "Cellar Key", "\xF0\x9F\x97\x9D", "uncommon", "quest", 0, 0, "none", 0, 0, "Opens the Rat Cellar door."));
    for (auto& i : c.items) if (i.id == "health_potion") i.sets_flag = "used_health_potion";
    Shop bram;
    bram.id = "brams_shop";
    bram.name = "Bram's General Store";
    bram.npc_id = "bram";
    bram.stock.push_back(ShopStock{"rusty_sword", 2.0});
    bram.stock.push_back(ShopStock{"oak_shield", 1.0});
    bram.stock.push_back(ShopStock{"health_potion", -1.0});
    bram.stock.push_back(ShopStock{"mana_potion", -1.0});
    c.shops.push_back(bram);
    Shop smith;
    smith.id = "blacksmith";
    smith.name = "Blacksmith";
    smith.npc_id = "smith";
    smith.markup = 1.2;
    smith.sell_rate = 0.6;
    smith.requires_flag = "met_blacksmith";
    smith.requires_value = "true";
    smith.stock.push_back(ShopStock{"knight_blade", 1.0});
    smith.stock.push_back(ShopStock{"dragonscale_armor", 1.0});
    c.shops.push_back(smith);
    Recipe antidote;
    antidote.id = "craft_antidote";
    antidote.result = "antidote";
    antidote.ingredients.push_back(Ingredient{"herb", 2.0});
    antidote.ingredients.push_back(Ingredient{"health_potion", 1.0});
    antidote.station_flag = "at_alchemy_table";
    antidote.craft_time = 2.0;
    c.recipes.push_back(antidote);
    Recipe bandage;
    bandage.id = "craft_bandage";
    bandage.result = "health_potion";
    bandage.ingredients.push_back(Ingredient{"herb", 1.0});
    c.recipes.push_back(bandage);
    return c;
}

} // namespace gameplay
} // namespace neon
