// =============================================================================
// NEON Engine - Inventory, Shop & Crafting (neon.inventory.v1)
// =============================================================================
// Item catalog with rarity colors, equip slots and stats; merchant shops
// bound to NPC ids with buy/sell prices; crafting recipes gated by station
// flags. The runtime tracks gold (a TriggerGraph flag) and the inventory
// grid from these definitions. Mirrors crates/neon-core/src/inventory.rs.
// =============================================================================
#pragma once
#include "core/types.h"
#include "serialization/json.h"
#include <string>
#include <unordered_map>
#include <vector>
namespace neon {
namespace gameplay {
using FlagMap = std::unordered_map<std::string, std::string>;
using CountMap = std::unordered_map<std::string, double>;

std::string rarity_color(const std::string& rarity);

struct Item {
    std::string id;
    std::string name;
    std::string icon;
    std::string color; // empty = rarity default
    std::string rarity = "common";
    std::string description;
    std::string kind = "misc"; // weapon|armor|consumable|material|quest|misc
    double buy_price = 0.0;
    double sell_price = 0.0;
    bool stackable = false;
    double max_stack = 1.0;
    std::string equip_slot = "none";
    double attack = 0.0;
    double defense = 0.0;
    std::string sets_flag;
    std::string display_color() const;
    json::Value to_json() const;
    static Item from_json(const json::Value& value);
};

struct ShopStock {
    std::string item;
    double stock = -1.0; // -1 = unlimited
};

struct Shop {
    std::string id;
    std::string name;
    std::string npc_id;
    double markup = 1.0;
    double sell_rate = 0.5;
    std::string requires_flag;
    std::string requires_op = "==";
    std::string requires_value;
    std::vector<ShopStock> stock;
    bool is_open(const FlagMap& flags) const;
    json::Value to_json() const;
    static Shop from_json(const json::Value& value);
};

struct Ingredient {
    std::string item;
    double count = 1.0;
};

struct Recipe {
    std::string id;
    std::string result;
    double result_count = 1.0;
    std::vector<Ingredient> ingredients;
    std::string station_flag;
    double craft_time = 0.0;
    json::Value to_json() const;
    static Recipe from_json(const json::Value& value);
};

struct InventoryConfig {
    std::string id = "inventory";
    std::vector<Item> items;
    std::vector<Shop> shops;
    std::vector<Recipe> recipes;
    double grid_columns = 6.0;
    double grid_rows = 4.0;
    std::string gold_flag = "gold";
    double starting_gold = 50.0;
    bool show_rarity_colors = true;
    bool show_item_names = true;
    bool confirm_sell_rare = true;

    const Item* item(const std::string& iid) const;
    const Shop* shop(const std::string& sid) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value shop_shelf(const std::string& shop_id, const FlagMap& flags) const;
    json::Value craft_check(const std::string& recipe_id, const CountMap& inventory,
                            const FlagMap& flags) const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static InventoryConfig make_preset(const std::string& name);
};

} // namespace gameplay
} // namespace neon
