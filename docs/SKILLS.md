# Gathering and crafting skills

Stage 10 ([stages/STAGE_10.md](stages/STAGE_10.md)). Harvesting nodes and crafting raise skills
from level 1 to 50. This page covers the skills, the XP curve and where XP comes from (milestone
6), and the levels nodes and recipes need, the XP falloff and the perks of a high skill (milestone
7), and what the game shows of them (milestone 11, [In the game](#in-the-game)). Stage 15 adds
[Fishing](#fishing).

## The skills

`assets:/data/skills/skills.json` (`bq/skills/Skills.h`):

| Skill | Kind | Trained by |
|---|---|---|
| Mining | gathering | ore nodes (copper, iron, coal, amethyst) |
| Woodcutting | gathering | trees (oak, pine) |
| Foraging | gathering | clay, flax, wildflowers |
| Fishing | gathering | catches from water ([Fishing](#fishing), Stage 15) |
| Smithing | crafting | smelting, the forge and lantern, metal and relic parts, upgrades |
| Carpentry | crafting | planks, workbenches, campfires, the alchemy table, wooden parts |
| Tailoring | crafting | leather, linen, bandages, cloth and hide parts |
| Enchanting | crafting | runes, the runeforge, gem parts, applying runes |
| Cooking | crafting | campfire recipes |
| Alchemy | crafting | vials and potions |


```json
{
  "max_level": 50,
  "xp": { "first": 50, "growth": 1.1 },
  "part_xp_per_tier": 6,
  "tier_levels": [1, 1, 3, 5, 8],
  "xp_falloff": { "grace": 5, "per_level": 0.1 },
  "perks": { "speed_per_level": 0.01, "max_speed": 0.4, "yield_per_level": 0.01, "max_yield": 0.3, "masterwork_per_level": 0.01, "max_masterwork": 0.2 },
  "upgrade": { "skill": "smithing", "xp": 15, "levels": [1, 2, 4, 6, 8] },
  "affix": { "skill": "enchanting", "xp": 15 },
  "skills": [
    { "id": "smithing", "name": "Smithing", "kind": "crafting", "icon": "anvil", "materials": ["metal", "relic"] }
  ]
}
```

| Field | Default | Notes |
|---|---|---|
| `max_level` | 50 | 2..99 |
| `xp.first`, `xp.growth` | 50, 1.1 | XP from level L to L+1 is `first × growth^(L-1)`, rounded: 50, 55, 61, ... About 53 000 XP in all to reach 50 |
| `skills[].id`, `name`, `icon` | | `kind` is `gathering` or `crafting` |
| `skills[].materials` | `[]` | material categories (`metal`, `wood`, `hide`, `cloth`, `gem`, `relic`) whose parts train this skill; each category trains one skill at most |
| `part_xp_per_tier` | 6 | crafting a part gives this times its material's tier |
| `upgrade`, `affix` | none | the skill and XP an upgrade at the forge and a rune at the runeforge give |
| `tier_levels` | `[1, 1, 3, 5, 8]` | the level of the part's skill a material tier needs (tier 1 first; past the end, the last). Rising, each 1..`max_level` |
| `upgrade.levels` | `[1, 2, 4, 6, 8]` | the `upgrade.skill` level to upgrade to +1, +2, ... |
| `xp_falloff.grace`, `per_level` | 5, 0.1 | full XP up to `grace` levels over the requirement, then `per_level` less for each level beyond |
| `perks.*_per_level`, `max_*` | 0.01; 0.4, 0.3, 0.2 | per level over the requirement, capped: gather time cut (`speed`), bonus unit chance (`yield`), masterwork chance. Each 0..1; `max_speed` at most 0.9 |

**Errors** (the content refuses to load): `skill a: kind must be gathering or crafting`,
`skill a defined twice`, `material category wood trains two skills`, `upgrade.skill names no
skill`, `max_level must be 2..99`, `tier_levels must rise, each 1..max_level`, `perks: every
value must be 0..1`, an unknown material category, and a block's `gather.skill` or a recipe's
`skill` that names no skill.

## Where XP comes from

- **Harvesting:** each gather node's `gather.skill` and `gather.xp` (`data/blocks`), paid when
  the harvest finishes: copper ore 8 Mining, iron 14, oak 6 Woodcutting, flax 5 Foraging.
- **Refining:** each recipe's `skill` and `xp` (`data/items/recipes.json`): oak planks 4
  Carpentry, a copper ingot 8 Smithing, a healing potion 12 Alchemy.
- **Parts:** the material's skill, `part_xp_per_tier` × tier: an oak hilt 6 Carpentry, a steel
  blade 18 Smithing.
- **Upgrades and runes:** `upgrade` and `affix` in `skills.json`.
- **Assembling** gear gives none: the parts did.

A skill stops at the max level. Going up a level says so in chat ("Your Carpentry is now level 2")
and as a toast, and fires `OnSkillXp` for scripts.

## Requirements

What a character may gather and craft depends on its skills:

| What | Needs | Shipped |
|---|---|---|
| A gather node | `gather.min_level` of `gather.skill` | iron ore Mining 2, pine Woodcutting 2, amethyst Mining 3; the rest 1 |
| A recipe | `min_level` of its `skill` | iron ingots Smithing 2, steel 3, gravesteel 4; Prospector's and Woodsman's runes Enchanting 2 |
| A part | its material's skill at `tier_levels[tier]` | tier 3 (steel, ruby, sapphire) 3, tier 4 (gravesteel) 5, tier 5 (Warden relics) 8 |
| An upgrade to +N | `upgrade.skill` at `upgrade.levels[N]` | +2 Smithing 2, +3 4, +4 6, +5 8 |

Below it the action is refused: "Needs Mining 2". Every station a new character builds
(workbench, forge, runeforge, campfire, alchemy table) needs level 1. The levels are low enough
that a character following the play-test quests (`data/quests/playtest.json`) meets them with
little extra gathering. Runes applied at the runeforge have no requirement.

**XP falloff.** Far above a requirement there is less to learn: XP is full up to 5 levels over
it, then 10 % less per level, and none from 15 over. Copper ore gives Mining XP to level 6 in
full and nothing from level 16.

**Perks**, for each level over the requirement (1 % a level by default):

- **Speed:** harvesting takes up to 40 % less time.
- **Bonus yield:** up to a 30 % chance of one more of the first drop of a harvest, of the first
  output of a recipe, or of the part crafted ("Crafted Oak Planks (+1 Oak Planks)").
- **Masterwork:** up to a 20 % chance that assembled gear comes out already at +1. The skill is
  the one the first part's material trains, measured against that material's tier.

**Dev:** servers with `--dev-commands` take `SetSkill` (123; ints: level, strs: skill, `""` = all),
on the client's Dev commands panel as Skills 1 / 10 / 50. `--no-skill-gates` lets anyone gather
and craft anything (the perks still follow the real level).

## Known recipes

A character knows every **basic** recipe: planks, ingots up to steel, leather and linen,
bandages, the stations, food, healing potions and the first runes, everything that has no
`"basic": false`. Existing characters therefore know what they knew before. The others are
learned from **recipe scrolls**: items with `"teaches": "<recipe>"`.

| Scroll | Teaches | From |
|---|---|---|
| Recipe: Gravesteel Ingot | `smelt_gravesteel` | the Master Smith (`smith_trainer`); crypt chests |
| Recipe: Prospector's Rune, Recipe: Woodsman's Rune | `rune_prospector`, `rune_woodsman` | the Master Enchanter (`enchanter_trainer`) |
| Recipe: Minor Mana Potion, Recipe: Stamina Tonic | `brew_mana`, `brew_stamina` | General Goods (`general_store`) |

The trainers are vendors, so buying a recipe is buying its scroll. Double click a scroll (or
"Learn" on its menu) to learn it; the scroll is used up. One whose recipe you know is refused and
kept, and its tooltip says so. Refining an unknown recipe is refused ("You don't know how to make
Gravesteel Ingot"), and the crafting window lists only the recipes you know.

Parts are not learned: any part can be crafted in any material, once the skill reaches the
material tier's level ([Requirements](#requirements)).

The content refuses a scroll that teaches an unknown recipe or a basic one. Learned recipes are
saved in `character_recipes` and sent in `RecipeState` (76). A recipe the data drops, or makes
basic, is forgotten when the character loads. Learning fires `OnRecipeLearned`.

## Shared nodes

Every gather node is shared for a while after its first harvest, so nobody steals it:

- The first harvest gives its drops and leaves the node standing. It lasts `game.json`
  `gathering.shared_seconds` (60 s) from then, or the node's own `gather.shared_seconds`.
- Everyone may harvest it once in that time. A second try is refused: "You already harvested this;
  it is left for others".
- Then it turns into its `depleted` block (copper ore into stone) and its `regrow_seconds` start.
  Anyone still harvesting it is stopped ("It's gone").
- `shared_seconds` 0 is the old way: used up at the first harvest.

The running-out is a world timer (node to depleted block), saved in `world_timers` with the
regrow timers, so a node pulled before a restart still runs out on time after it. Who has
harvested it is not saved: after a restart, everyone may harvest a still-standing node once more.
A node whose block is replaced while shared (a script, the editor) starts over.

## Fishing

Stage 15 milestone 10 ([STAGE_15.md](stages/STAGE_15.md)). Code: `bq/skills/Fishing.h`,
`src/shared/bq/sim/GameServerFishing.cpp`, `src/client/ClientFishing.cpp`.

**The rod.** The `fishing_rod` gear template (`"tool": "rod"`, held as a weapon) is assembled at
a workbench from a `fishing_pole` (wood, 3 of the material) and a `bowstring` as the line
(cloth or hide). It does no damage.

**A catch, step by step** (the server decides each step; E does all of it on the client):

1. **Cast:** with the rod held, press E looking at water within `range` (12 m). It can't be done
   dead, stunned, riding, swimming or climbing, or in a dungeon. The client steps along the view
   for the first water cell, since raycasts pass through water. The bobber lands on the surface.
   The biome there and the water's depth (cells of water under the surface) pick the catch table.
2. **Bite:** 4–15 s later (`bite_min`, `bite_max`) the bobber dips, and the gather bar reads "A
   bite! Press E". Pressing E before the bite scares the fish off. If no E comes within
   `hook_window` (1 s, plus 0.25 s for the round trip), it gets away.
3. **Hook:** what's on the line is rolled from the table's catches that the angler's Fishing level
   allows, by `weight`.
4. **Reel:** hold E to pull. `pull_seconds` (3) of pulling lands it, but each second of pulling
   strains the line `strain_rate` (0.45) × the catch's `strength`. Let go and the strain eases
   (`ease_rate` 0.6 a second), but the fish takes back `slip_rate` (0.08) of the progress a second.
   At strain 1 the line snaps. A fish not landed in `reel_timeout` (12 s) gets away.
5. **Landed:** the item goes in the bag ("You caught Pike!"; with a full bag it's let go), and the
   catch's `xp` goes to Fishing, with the usual falloff above its `skill`. Fishing gives no
   adventure XP. `OnFishCaught` fires.

Moving more than `move_tolerance` (1 m), being hit, putting the rod away, or any of the cast's
blockers brings the line in. So does `FishStop`.

**Buying and selling fish** (Stage 15 milestone 13): fish are `food`, so the Innkeeper pays its
food rate (45% of the value: about 1 gold for a perch, 13 for a sturgeon) and sells River Perch (2 for
8 gold) and Speckled Trout (11 gold, 6 a restock). No vendor sells the rod: it's gear built from
parts, and vendors stock only stack items; it costs 3 wood and a bowstring at a workbench.

**A bottle** (`"rumor": true`, no item) holds a rumour the angler hasn't heard, from any place
([DIALOGUE.md](DIALOGUE.md#rumors)). It is learned as if overheard (a lead too, if the rumour has one), and
`OnRumorHeard` fires. With none left, "the note inside is too faded to read".

```json
{
  "config": { "range": 12, "bite_min": 4, "bite_max": 15, "hook_window": 1.0, "pull_seconds": 3,
              "strain_rate": 0.45, "ease_rate": 0.6, "slip_rate": 0.08, "reel_timeout": 12, "move_tolerance": 1.0 },
  "tables": [
    { "id": "shallows", "biomes": ["plains", "forest", "hills"], "min_depth": 1, "max_depth": 2,
      "catches": [ { "item": "perch", "weight": 30, "skill": 1, "xp": 8, "strength": 0.9 },
                   { "rumor": true, "weight": 3, "xp": 10, "strength": 0.5, "rare": true } ] }
  ]
}
```

Every file in `assets/data/fishing/` is read. The first table that names the biome and covers the
depth is used. A catch's `strength` is 0.3..3, and `rare` marks it for `OnFishCaught`.

| Table | Where | Catches (Fishing level) |
|---|---|---|
| `shallows` | plains, forest, hills; 1–2 deep | minnow, perch (1), speckled trout (8), river eel (15) |
| `deep_lakes` | plains, forest, hills; 3+ deep | perch, carp (1), pike (12), sturgeon (30), a seal (25) |
| `cold_waters` | snow, mountains | icefin (1), trout (8), frost salmon (20), a seal (25) |
| `oasis` | desert | sand catfish (1), golden carp (18, rare) |

Every table also has an old boot and a tangle of weed (junk, 1 gold), and a bottle. The seals are
the four set seals ([gear sets](ITEMS_AND_CRAFTING.md#gear-sets)), one weight each.

**Cooking the catch** (at a campfire; the dishes are food, 10 minutes each):

| Recipe | Cooking | From | Dish | Buff |
|---|---|---|---|---|
| Grilled Fish | 1 | 3 minnows, or a perch, carp, catfish or icefin | Grilled Fish | Fish Supper: +20 stamina, +10 health |
| Smoked Trout | 5 | trout, a plank | Smoked Trout | Trout Wits: +5% spell power, +1 mana regen |
| Eel Stew | 8 | eel, a wildflower | Eel Stew | Eel Ward: +8 armor |
| Pike Steak | 10 | pike (makes 2) | Pike Steak | Pike Strength: +5% damage |
| Salmon Fillet | 14 | frost salmon (makes 2) | Salmon Fillet | Salmon Vigor: +40 health, +20% stamina regen |
| Angler's Feast | 25 | sturgeon, 2 apples, a wildflower (makes 4) | Angler's Feast | +30 health, +3% crit |

**The checks** (the content refuses to load): a table needs an id, biomes, `1 <= min_depth <=
max_depth` and catches, and at least one catch a level 1 angler can make; a table id appears once;
a catch needs an item or `rumor`, `weight` ≥ 1, `skill` ≥ 1 and `strength` 0.3..3; every biome
and item must exist; with any tables there must be a `fishing` skill and a `"tool": "rod"`
template; the `config` values are bounded.

**On the wire** (protocol v27): `FishCast` (197; the water cell), `FishHook` (198), `FishReel` (199;
1 pulling, 0 easing off) and `FishStop` (200). `FishingState` (100) carries the phase (none,
waiting, bite, reeling), the bobber, the strain, the progress, the time left and whether you're
pulling. It is sent when the phase changes and 10 times a second while reeling. The client shows it
on the gather bar and draws the bobber and a line of beads from the rod's tip. Nothing about
fishing is saved but the skill and the catch.

## In the game

Milestone 11. What the client shows (`src/client/ui/CharacterUi.cpp`, `CraftingUi.cpp`):

- **The Skills tab** of the character window (P, then the tab; **Shift+P** opens it directly):
  gathering skills, then crafting skills, each with its level and an XP bar for the current level
  (gold at the cap). Under a skill, the next level that opens something and what: nodes (by their
  first drop), recipes, part materials ("Gravesteel parts") and upgrade steps. Then the recipes
  learned from scrolls.
- **The crafting window:**
  - each recipe card shows the level it needs, in green or red with yours ("Needs Smithing 3
    (you: 2)"); below it, Craft is greyed out;
  - each card's footer shows the XP the craft would give at your level after the falloff
    ("+12 Alchemy XP"), or that it gives none;
  - recipes still to learn are listed after the known ones, greyed, with where to learn them;
  - add-ins: a toggle per add-in, how many are chosen of the slots, and the variant in the
    output's name;
  - parts: a material shows the level it needs in the list; the details show the requirement and
    the XP; upgrades show the Smithing level the next step needs.

The server still checks all of it. `Client --ui-screenshot` writes `skills.png`,
`crafting_parts.png` and `crafting_addins.png` with sample skills (Mining 4, Smithing 3,
Carpentry 5...) and one learned recipe.

## On the wire and in the save

- **`SkillState`** (75, protocol v17): total XP per skill. Every skill with XP at join (`full`),
  then the ones that changed, at most once a tick. The client keeps them in `m_game.skills` and
  the test bot in `BotClient::skills()`; levels come from the same `skills.json`.
- **Saved** in `character_skills` (account, skill, xp; schema v6) with the rest of the character.
  Skills the data no longer has are dropped when the character loads, and XP above the cap is cut
  to it.

## Tests

`test_skills.cpp`: the shipped skills, the curve, parts, upgrades and runes, every node and recipe
naming a skill, `SkillSet`, the refusals, `SkillState`, the save; over ENet a harvest and refining
giving XP, the level-up message, a part, and the skills after a restart. Milestone 7: the tier and
upgrade levels, the falloff, the perk caps and their refusals; over ENet pine logs and iron ingots
refused below their level, `SetSkill`, a bonus ore with no XP far above copper, a bonus plank, a
bonus part, a masterwork staff, and an upgrade refused for want of Smithing.
Milestone 9 (`test_skills.cpp`): every learned recipe has a scroll that a vendor sells,
`RecipeState`, `character_recipes`; over ENet a recipe refused, learned from a scroll, a second
scroll refused, crafted, and known after a restart.
Milestone 10: variants, names and bonuses, `refine` with add-ins, and over ENet a potion with
two add-ins, the refusals, and the variant used. Milestone 11 is client UI, checked with the
offline screenshots.
`test_fishing.cpp` (Stage 15): the skill, the rod, a table for every biome and depth, the dishes and
their buffs, the refusals and `FishingState`; over ENet no rod, not water, a cast, too soon, a missed
bite, a catch giving Fishing XP, a snapped line, and moving and `FishStop` bringing the line in.
`test_shared_nodes.cpp` (milestone 8): two players on one node, the second try refused, running
out and regrowing, and a node's lifetime over a restart.
