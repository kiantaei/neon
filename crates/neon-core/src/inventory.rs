//! Inventory, Shop & Crafting model (`neon.inventory.v1`).
//!
//! Item catalog with rarity colors, equip slots and stats; merchant shops
//! bound to NPC ids with buy/sell prices; crafting recipes gated by station
//! flags. The runtime tracks the player's gold (a TriggerGraph flag) and the
//! inventory grid from these definitions — buy, sell, craft and equip all run
//! off this data with zero hand-written JSON.

use crate::dialogue::eval_compare;
use crate::Json;
use std::collections::HashMap;

pub const RARITIES: &[&str] = &["common", "uncommon", "rare", "epic", "legendary"];
pub const EQUIP_SLOTS: &[&str] = &["none", "weapon", "shield", "helmet", "armor", "boots", "amulet", "ring"];

#[derive(Debug, Clone)]
pub struct Item {
    pub id: String,
    pub name: String,
    /// Short glyph/emoji shown in the grid cell.
    pub icon: String,
    /// CSS color used for the rarity frame (overrides the rarity default).
    pub color: String,
    /// `common` | `uncommon` | `rare` | `epic` | `legendary`
    pub rarity: String,
    pub description: String,
    /// `weapon` | `armor` | `consumable` | `material` | `quest` | `misc`
    pub kind: String,
    pub buy_price: f64,
    pub sell_price: f64,
    pub stackable: bool,
    pub max_stack: f64,
    /// Equip slot: none | weapon | shield | helmet | armor | boots | amulet | ring
    pub equip_slot: String,
    pub attack: f64,
    pub defense: f64,
    /// Flag set on use/equip (potions heal via TriggerGraph, quest items etc.).
    pub sets_flag: String,
}

#[derive(Debug, Clone)]
pub struct ShopStock {
    pub item: String,
    /// -1 = unlimited.
    pub stock: f64,
}

#[derive(Debug, Clone)]
pub struct Shop {
    pub id: String,
    pub name: String,
    /// NPC id of the merchant (NPC Creator).
    pub npc_id: String,
    /// Price multiplier applied to item buy prices here.
    pub markup: f64,
    /// Sell multiplier: merchants pay this fraction of sell_price.
    pub sell_rate: f64,
    /// Optional flag that must match for the shop to open.
    pub requires_flag: String,
    pub requires_op: String,
    pub requires_value: String,
    pub stock: Vec<ShopStock>,
}

#[derive(Debug, Clone)]
pub struct Ingredient {
    pub item: String,
    pub count: f64,
}

#[derive(Debug, Clone)]
pub struct Recipe {
    pub id: String,
    pub result: String,
    pub result_count: f64,
    pub ingredients: Vec<Ingredient>,
    /// Crafting station flag that must be true (`station==true`) to craft.
    pub station_flag: String,
    /// Seconds the craft takes (for a progress bar); 0 = instant.
    pub craft_time: f64,
}

#[derive(Debug, Clone)]
pub struct InventoryConfig {
    pub id: String,
    pub items: Vec<Item>,
    pub shops: Vec<Shop>,
    pub recipes: Vec<Recipe>,
    /// Grid dimensions of the player inventory UI.
    pub grid_columns: f64,
    pub grid_rows: f64,
    /// Starting gold flag name (TriggerGraph numeric flag).
    pub gold_flag: String,
    pub starting_gold: f64,
    pub show_rarity_colors: bool,
    pub show_item_names: bool,
    pub confirm_sell_rare: bool,
}

fn s(v: &Json, k: &str) -> String {
    v.get(k).and_then(Json::as_str).unwrap_or("").to_string()
}
fn n(v: &Json, k: &str, d: f64) -> f64 {
    v.get(k).and_then(Json::as_f64).unwrap_or(d)
}
fn arr(v: &Json, k: &str) -> Vec<Json> {
    v.get(k).and_then(Json::as_array).map(|a| a.to_vec()).unwrap_or_default()
}

pub fn rarity_color(rarity: &str) -> &'static str {
    match rarity {
        "uncommon" => "#7bd88f",
        "rare" => "#6db3f2",
        "epic" => "#c792ea",
        "legendary" => "#ffb84d",
        _ => "#9aa3ad",
    }
}

impl Item {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("icon", self.icon.clone().into()),
            ("color", self.color.clone().into()),
            ("rarity", self.rarity.clone().into()),
            ("description", self.description.clone().into()),
            ("kind", self.kind.clone().into()),
            ("buy_price", self.buy_price.into()),
            ("sell_price", self.sell_price.into()),
            ("stackable", self.stackable.into()),
            ("max_stack", self.max_stack.into()),
            ("equip_slot", self.equip_slot.clone().into()),
            ("attack", self.attack.into()),
            ("defense", self.defense.into()),
            ("sets_flag", self.sets_flag.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            icon: s(v, "icon"),
            color: s(v, "color"),
            rarity: { let r = s(v, "rarity"); if r.is_empty() { "common".into() } else { r } },
            description: s(v, "description"),
            kind: { let k = s(v, "kind"); if k.is_empty() { "misc".into() } else { k } },
            buy_price: n(v, "buy_price", 0.0),
            sell_price: n(v, "sell_price", 0.0),
            stackable: v.get("stackable").and_then(Json::as_bool).unwrap_or(false),
            max_stack: n(v, "max_stack", 1.0),
            equip_slot: { let e = s(v, "equip_slot"); if e.is_empty() { "none".into() } else { e } },
            attack: n(v, "attack", 0.0),
            defense: n(v, "defense", 0.0),
            sets_flag: s(v, "sets_flag"),
        }
    }
    pub fn display_color(&self) -> String {
        if self.color.is_empty() {
            rarity_color(&self.rarity).to_string()
        } else {
            self.color.clone()
        }
    }
}
impl Shop {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("npc_id", self.npc_id.clone().into()),
            ("markup", self.markup.into()),
            ("sell_rate", self.sell_rate.into()),
            ("requires_flag", self.requires_flag.clone().into()),
            ("requires_op", self.requires_op.clone().into()),
            ("requires_value", self.requires_value.clone().into()),
            ("stock", Json::Array(self.stock.iter().map(|st| Json::obj([
                ("item", st.item.clone().into()),
                ("stock", st.stock.into()),
            ])).collect())),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            npc_id: s(v, "npc_id"),
            markup: n(v, "markup", 1.0),
            sell_rate: n(v, "sell_rate", 0.5),
            requires_flag: s(v, "requires_flag"),
            requires_op: { let o = s(v, "requires_op"); if o.is_empty() { "==".into() } else { o } },
            requires_value: s(v, "requires_value"),
            stock: arr(v, "stock").iter().map(|x| ShopStock {
                item: s(x, "item"),
                stock: n(x, "stock", -1.0),
            }).collect(),
        }
    }
    pub fn is_open(&self, flags: &HashMap<String, String>) -> bool {
        if self.requires_flag.is_empty() {
            return true;
        }
        let cur = flags.get(&self.requires_flag).map(|x| x.as_str()).unwrap_or("");
        eval_compare(cur, &self.requires_op, &self.requires_value)
    }
}
impl Recipe {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("result", self.result.clone().into()),
            ("result_count", self.result_count.into()),
            ("ingredients", Json::Array(self.ingredients.iter().map(|i| Json::obj([
                ("item", i.item.clone().into()),
                ("count", i.count.into()),
            ])).collect())),
            ("station_flag", self.station_flag.clone().into()),
            ("craft_time", self.craft_time.into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            result: s(v, "result"),
            result_count: n(v, "result_count", 1.0),
            ingredients: arr(v, "ingredients").iter().map(|x| Ingredient {
                item: s(x, "item"),
                count: n(x, "count", 1.0),
            }).collect(),
            station_flag: s(v, "station_flag"),
            craft_time: n(v, "craft_time", 0.0),
        }
    }
}

impl Default for InventoryConfig {
    fn default() -> Self {
        Self {
            id: "inventory".to_string(),
            items: Vec::new(),
            shops: Vec::new(),
            recipes: Vec::new(),
            grid_columns: 6.0,
            grid_rows: 4.0,
            gold_flag: "gold".to_string(),
            starting_gold: 50.0,
            show_rarity_colors: true,
            show_item_names: true,
            confirm_sell_rare: true,
        }
    }
}
impl InventoryConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.inventory.v1".into()),
            ("id", self.id.clone().into()),
            ("items", Json::Array(self.items.iter().map(Item::to_json).collect())),
            ("shops", Json::Array(self.shops.iter().map(Shop::to_json).collect())),
            ("recipes", Json::Array(self.recipes.iter().map(Recipe::to_json).collect())),
            ("grid_columns", self.grid_columns.into()),
            ("grid_rows", self.grid_rows.into()),
            ("gold_flag", self.gold_flag.clone().into()),
            ("starting_gold", self.starting_gold.into()),
            ("show_rarity_colors", self.show_rarity_colors.into()),
            ("show_item_names", self.show_item_names.into()),
            ("confirm_sell_rare", self.confirm_sell_rare.into()),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let mut c = Self::default();
        let id = s(val, "id");
        if !id.is_empty() { c.id = id; }
        c.items = arr(val, "items").iter().map(Item::from_json).collect();
        c.shops = arr(val, "shops").iter().map(Shop::from_json).collect();
        c.recipes = arr(val, "recipes").iter().map(Recipe::from_json).collect();
        c.grid_columns = n(val, "grid_columns", 6.0);
        c.grid_rows = n(val, "grid_rows", 4.0);
        let g = s(val, "gold_flag");
        if !g.is_empty() { c.gold_flag = g; }
        c.starting_gold = n(val, "starting_gold", 50.0);
        c.show_rarity_colors = val.get("show_rarity_colors").and_then(Json::as_bool).unwrap_or(true);
        c.show_item_names = val.get("show_item_names").and_then(Json::as_bool).unwrap_or(true);
        c.confirm_sell_rare = val.get("confirm_sell_rare").and_then(Json::as_bool).unwrap_or(true);
        Ok(c)
    }
    pub fn item(&self, id: &str) -> Option<&Item> {
        self.items.iter().find(|i| i.id == id)
    }
    pub fn shop(&self, id: &str) -> Option<&Shop> {
        self.shops.iter().find(|sh| sh.id == id)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for i in &self.items {
            if i.id.is_empty() {
                issues.push("error: item without an id".to_string());
            } else if !seen.insert(i.id.as_str()) {
                issues.push(format!("error: duplicate item id '{}'", i.id));
            }
            if !RARITIES.contains(&i.rarity.as_str()) {
                issues.push(format!("warning: item '{}' has unknown rarity '{}'", i.id, i.rarity));
            }
            if !EQUIP_SLOTS.contains(&i.equip_slot.as_str()) {
                issues.push(format!("warning: item '{}' has unknown equip slot '{}'", i.id, i.equip_slot));
            }
        }
        for sh in &self.shops {
            for st in &sh.stock {
                if self.item(&st.item).is_none() {
                    issues.push(format!("warning: shop '{}' stocks unknown item '{}'", sh.id, st.item));
                }
            }
        }
        for r in &self.recipes {
            if self.item(&r.result).is_none() {
                issues.push(format!("warning: recipe '{}' result '{}' is not in the catalog", r.id, r.result));
            }
            for ing in &r.ingredients {
                if self.item(&ing.item).is_none() {
                    issues.push(format!("warning: recipe '{}' needs unknown item '{}'", r.id, ing.item));
                }
            }
        }
        issues
    }
    /// Full shop shelf for the IDE preview / runtime: every stocked item with
    /// its final price at this shop, rarity color and stock level.
    pub fn shop_shelf(&self, shop_id: &str, flags: &HashMap<String, String>) -> Json {
        let Some(shop) = self.shop(shop_id) else {
            return Json::obj([("error", format!("unknown shop '{shop_id}'").into())]);
        };
        Json::obj([
            ("shop", shop.id.clone().into()),
            ("name", shop.name.clone().into()),
            ("npc_id", shop.npc_id.clone().into()),
            ("open", shop.is_open(flags).into()),
            ("markup", shop.markup.into()),
            ("sell_rate", shop.sell_rate.into()),
            ("items", Json::Array(shop.stock.iter().filter_map(|st| {
                let item = self.item(&st.item)?;
                Some(Json::obj([
                    ("id", item.id.clone().into()),
                    ("name", item.name.clone().into()),
                    ("icon", item.icon.clone().into()),
                    ("rarity", item.rarity.clone().into()),
                    ("color", item.display_color().into()),
                    ("kind", item.kind.clone().into()),
                    ("equip_slot", item.equip_slot.clone().into()),
                    ("attack", item.attack.into()),
                    ("defense", item.defense.into()),
                    ("price", (item.buy_price * shop.markup).round().into()),
                    ("sell_value", (item.sell_price * shop.sell_rate).round().into()),
                    ("stock", st.stock.into()),
                    ("description", item.description.clone().into()),
                ]))
            }).collect())),
        ])
    }
    /// Checks whether a recipe can be crafted from an inventory map
    /// (`item_id -> count`) and station flags; returns readiness + missing list.
    pub fn craft_check(&self, recipe_id: &str, inventory: &HashMap<String, f64>, flags: &HashMap<String, String>) -> Json {
        let Some(r) = self.recipes.iter().find(|x| x.id == recipe_id) else {
            return Json::obj([("error", format!("unknown recipe '{recipe_id}'").into())]);
        };
        let station_ok = r.station_flag.is_empty()
            || flags.get(&r.station_flag).map(|x| x.as_str()).unwrap_or("") == "true";
        let mut missing: Vec<Json> = Vec::new();
        for ing in &r.ingredients {
            let have = inventory.get(&ing.item).copied().unwrap_or(0.0);
            if have < ing.count {
                missing.push(Json::obj([
                    ("item", ing.item.clone().into()),
                    ("need", ing.count.into()),
                    ("have", have.into()),
                ]));
            }
        }
        Json::obj([
            ("recipe", r.id.clone().into()),
            ("result", r.result.clone().into()),
            ("result_count", r.result_count.into()),
            ("can_craft", (station_ok && missing.is_empty()).into()),
            ("station_ok", station_ok.into()),
            ("station_flag", r.station_flag.clone().into()),
            ("craft_time", r.craft_time.into()),
            ("missing", Json::Array(missing)),
            ("ingredients", Json::Array(r.ingredients.iter().map(|i| Json::obj([
                ("item", i.item.clone().into()),
                ("count", i.count.into()),
            ])).collect())),
        ])
    }
    pub fn preset(name: &str) -> Self {
        let mut c = Self::default();
        let item = |id: &str, name: &str, icon: &str, rarity: &str, kind: &str, buy: f64, sell: f64,
                    slot: &str, atk: f64, def: f64, desc: &str| Item {
            id: id.into(), name: name.into(), icon: icon.into(), color: String::new(),
            rarity: rarity.into(), description: desc.into(), kind: kind.into(),
            buy_price: buy, sell_price: sell, stackable: kind != "weapon" && slot == "none",
            max_stack: if kind == "weapon" { 1.0 } else { 99.0 },
            equip_slot: slot.into(), attack: atk, defense: def, sets_flag: String::new(),
        };
        c.items = vec![
            item("rusty_sword", "Rusty Sword", "⚔", "common", "weapon", 40.0, 12.0, "weapon", 8.0, 0.0, "An old but honest blade."),
            item("oak_shield", "Oak Shield", "⛨", "uncommon", "armor", 90.0, 30.0, "shield", 0.0, 6.0, "Sturdy oak, iron rim."),
            item("health_potion", "Health Potion", "🧪", "common", "consumable", 25.0, 8.0, "none", 0.0, 0.0, "Restores 40 health."),
            item("mana_potion", "Mana Potion", "🔷", "common", "consumable", 30.0, 10.0, "none", 0.0, 0.0, "Restores 30 mana."),
            item("rat_tail", "Rat Tail", "🐀", "common", "material", 5.0, 2.0, "none", 0.0, 0.0, "Quest material from the cellar."),
            item("herb", "Moon Herb", "🌿", "uncommon", "material", 15.0, 5.0, "none", 0.0, 0.0, "Glows faintly at night."),
            item("antidote", "Rat Antidote", "🍶", "rare", "consumable", 120.0, 40.0, "none", 0.0, 0.0, "Cures rat poison."),
            item("knight_blade", "Knight Blade", "🗡", "epic", "weapon", 450.0, 150.0, "weapon", 26.0, 0.0, "Forged for the royal guard."),
            item("dragonscale_armor", "Dragonscale Armor", "🐉", "legendary", "armor", 1200.0, 400.0, "armor", 0.0, 18.0, "Scales from an ancient dragon."),
            item("cellar_key", "Cellar Key", "🗝", "uncommon", "quest", 0.0, 0.0, "none", 0.0, 0.0, "Opens the Rat Cellar door."),
        ];
        if let Some(p) = c.items.iter_mut().find(|i| i.id == "health_potion") {
            p.sets_flag = "used_health_potion".into();
        }
        c.shops = vec![
            Shop {
                id: "brams_shop".into(),
                name: "Bram's General Store".into(),
                npc_id: "bram".into(),
                markup: 1.0,
                sell_rate: 0.5,
                requires_flag: String::new(),
                requires_op: "==".into(),
                requires_value: String::new(),
                stock: vec![
                    ShopStock { item: "rusty_sword".into(), stock: 2.0 },
                    ShopStock { item: "oak_shield".into(), stock: 1.0 },
                    ShopStock { item: "health_potion".into(), stock: -1.0 },
                    ShopStock { item: "mana_potion".into(), stock: -1.0 },
                ],
            },
            Shop {
                id: "blacksmith".into(),
                name: "Blacksmith".into(),
                npc_id: "smith".into(),
                markup: 1.2,
                sell_rate: 0.6,
                requires_flag: "met_blacksmith".into(),
                requires_op: "==".into(),
                requires_value: "true".into(),
                stock: vec![
                    ShopStock { item: "knight_blade".into(), stock: 1.0 },
                    ShopStock { item: "dragonscale_armor".into(), stock: 1.0 },
                ],
            },
        ];
        c.recipes = vec![
            Recipe {
                id: "craft_antidote".into(),
                result: "antidote".into(),
                result_count: 1.0,
                ingredients: vec![
                    Ingredient { item: "herb".into(), count: 2.0 },
                    Ingredient { item: "health_potion".into(), count: 1.0 },
                ],
                station_flag: "at_alchemy_table".into(),
                craft_time: 2.0,
            },
            Recipe {
                id: "craft_bandage".into(),
                result: "health_potion".into(),
                result_count: 1.0,
                ingredients: vec![Ingredient { item: "herb".into(), count: 1.0 }],
                station_flag: String::new(),
                craft_time: 0.0,
            },
        ];
        let _ = name;
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_roundtrips_and_validates() {
        let c = InventoryConfig::preset("default");
        let j = c.to_json();
        let back = InventoryConfig::from_json(&j).unwrap();
        assert_eq!(back.items.len(), 10);
        assert_eq!(back.shops.len(), 2);
        assert_eq!(back.recipes.len(), 2);
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.inventory.v1"));
        assert!(back.validate().iter().all(|i| !i.starts_with("error:")));
    }
    #[test]
    fn shop_shelf_prices_and_gating() {
        let c = InventoryConfig::preset("default");
        let mut flags = HashMap::new();
        let shelf = c.shop_shelf("brams_shop", &flags);
        assert_eq!(shelf.get("open").and_then(Json::as_bool), Some(true));
        let items = shelf.get("items").and_then(Json::as_array).unwrap();
        assert_eq!(items.len(), 4);
        // Blacksmith is gated behind met_blacksmith == true.
        let locked = c.shop_shelf("blacksmith", &flags);
        assert_eq!(locked.get("open").and_then(Json::as_bool), Some(false));
        flags.insert("met_blacksmith".into(), "true".into());
        let open = c.shop_shelf("blacksmith", &flags);
        assert_eq!(open.get("open").and_then(Json::as_bool), Some(true));
        let sword = open.get("items").and_then(Json::as_array).unwrap()[0].clone();
        assert_eq!(sword.get("price").and_then(Json::as_f64), Some(540.0)); // 450 * 1.2
    }
    #[test]
    fn craft_check_reports_missing() {
        let c = InventoryConfig::preset("default");
        let mut inv = HashMap::new();
        inv.insert("herb".to_string(), 1.0);
        let mut flags = HashMap::new();
        let chk = c.craft_check("craft_antidote", &inv, &flags);
        assert_eq!(chk.get("can_craft").and_then(Json::as_bool), Some(false));
        assert_eq!(chk.get("station_ok").and_then(Json::as_bool), Some(false));
        assert_eq!(chk.get("missing").and_then(Json::as_array).unwrap().len(), 2);
        inv.insert("herb".to_string(), 3.0);
        inv.insert("health_potion".to_string(), 1.0);
        flags.insert("at_alchemy_table".into(), "true".into());
        let ok = c.craft_check("craft_antidote", &inv, &flags);
        assert_eq!(ok.get("can_craft").and_then(Json::as_bool), Some(true));
    }
}
