# The Cursed Soul (Behavior pack)

Story addon: fake players, 6 biome tasks, real vs fake temple search (2 minutes), ritual fight with the cursed soul, chapter 2 ending.

## Install
1. Copy the `BP` folder into Minecraft's `behavior_packs` folder, or zip it as `.mcaddon`.
2. Turn on **Beta APIs / Script API** in the world settings for this addon.
3. Create a new world with the pack applied, then join.

## What happens
- **Intro:** titles and sounds play when you join for the first time.
- **Fake players (Aarav, Mira, Kabir, Sana):** they follow you around and reply in chat when you say their names.
- **Biome tasks:** stand in plains, forest, desert, snowy plains, jungle and swamp for 45 seconds each. You get one mythical item per biome.
- **Temple search:** one altar is real (soul soil), four are fake (deepslate). Stand on the real one for 3 seconds, three times, within 120 seconds.
- **Ritual:** the cursed soul (a husk) appears. Kill it to win, or die and the soul wins.
- **Ending:** if you win, chapter 2 shows a small fragment. If the soul wins, a child monster appears first, then chapter 2.

## Honest limits (please check when testing)
- The `@minecraft/server` version in `manifest.json` must match your game. Change it if the addon fails to load.
- Biome detection uses `execute if biome`. Confirm it works on your version.
- Mythical items are vanilla items with custom names and lore. Custom textures and animated equips need a resource pack, which is not included yet.
- NPCs are villagers with name tags. Real player skins are not possible from script.
- The temple is built from blocks at the spawn point. It needs an open flat area.

## Version 1.26.70 update
- `@minecraft/server` is set to 2.9.0, the version Microsoft lists for 1.26.40. If your 1.26.70 needs a newer one, change it in `manifest.json`.
- Tasks are harder: 90 seconds in each biome plus 5 hostile kills, and leaving the biome resets the timer.
- Temple search: 6 altars, 150 seconds, hold 5 seconds on the real one. The real one whispers soul particles.
- Ritual: 3 phases. Echoes at half health, and a faster particle aura at 20%.
