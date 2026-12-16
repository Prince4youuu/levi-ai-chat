// THE CURSED SOUL - behaviour script.
// Chapter 1: intro scene, fake players (NPCs), 6 biome tasks, real vs fake temple search, ritual fight, chapter 2 ending.
// Built against @minecraft/server (see manifest.json). Progress is kept in player tags and a world property.
import { world, system, ItemStack } from "@minecraft/server";

const NPC_TAG = "npc_fake";
const NPC_NAMES = ["Aarav", "Mira", "Kabir", "Sana"];
const NPC_LINES = [
  "Bhai tu kidhar se aaya?",
  "Mujhe bhi ek mythical item mila tha!",
  "Temple ke paas mat jaana, wahan kuch ajeeb hai.",
  "Kya tu real hai?",
];
const WANDER_RANGE = 7;
const SEARCH_SECONDS = 120;   // time to find the real temple
const BIOME_SECONDS = 45;     // stand in each biome this long to earn its item

// Each biome task gives one mythical item. The biome id is the vanilla biome name.
const BIOME_TASKS = [
  { biome: "plains",       item: "minecraft:lantern",         name: "Moonlit Lantern",   lore: "Glows when someone lies to you." },
  { biome: "forest",       item: "minecraft:bow",             name: "Whisper Bow",       lore: "Arrows that remember where they were fired." },
  { biome: "desert",       item: "minecraft:clock",           name: "Sand Hourglass",    lore: "Time moves slower near the dead." },
  { biome: "snowy_plains", item: "minecraft:blue_ice",        name: "Frost Shard",       lore: "Cold enough to keep a soul still." },
  { biome: "jungle",       item: "minecraft:emerald",         name: "Jungle Idol",       lore: "Whispers the names of the fake ones." },
  { biome: "swamp",        item: "minecraft:fermented_spider_eye", name: "Swamp Charm", lore: "Smells like the truth." },
];

// ---------------------------------------------------------------- helpers
const prop = (k, v) => (v === undefined ? world.getDynamicProperty(k) : world.setDynamicProperty(k, v));
const stageOf = (p) => (p.hasTag("stage_chapter2") ? 9 : p.hasTag("stage_ritual") ? 8 : p.hasTag("stage_search") ? 7 : 1);
const setStage = (p, s) => {
  for (const t of p.getTags()) if (t.startsWith("stage_")) p.removeTag(t);
  p.addTag(`stage_${s}`);
};
const title = (p, text, sub = "", stay = 60) =>
  p.onScreenDisplay.setTitle(text, { subtitle: sub, fadeInDuration: 10, stayDuration: stay, fadeOutDuration: 12 });
const sound = (p, id, vol = 0.8, pitch = 1) => p.playSound(id, { volume: vol, pitch });
const give = (p, def) => {
  const inv = p.getComponent("minecraft:inventory").container;
  const item = new ItemStack(def.item, 1);
  item.nameTag = def.name;
  item.setLore([def.lore]);
  inv.addItem(item);
};
const anchor = () => {
  const raw = prop("anchor");
  return raw ? JSON.parse(raw) : { x: 0, y: 64, z: 0 };
};

// ---------------------------------------------------------------- intro scene (plays once, before the world feels normal)
function playIntro(p) {
  const steps = [
    [0,   "", "", 40],
    [60,  "A village. A temple.", "", 80],
    [180, "Inside the temple", "something has been sealed for a very long time", 90],
    [330, "A girl touches the seal", "", 60],
    [400, "Rituals breaks", "", 80],
    [500, "The soul gets inside her", "", 100],
    [660, "THE CURSED SOUL", "Her soul is gone. Find it again.", 140],
  ];
  steps.forEach(([t, a, b, stay]) => {
    system.runTimeout(() => {
      if (!p.isValid()) return;
      if (a) title(p, a, b, stay);
      if (t === 400) sound(p, "random.anvil_land", 0.6, 0.6);
      if (t === 500) sound(p, "mob.wither.spawn", 0.5, 0.7);
      if (t === 660) sound(p, "mob.wither.death", 0.7, 0.9);
    }, t);
  });
  system.runTimeout(() => {
    if (!p.isValid()) return;
    p.sendMessage("§7Tip: village ke NPCs se baat karo. Har biome mein ek mythical task hai.");
  }, 700);
}

// ---------------------------------------------------------------- spawn
world.afterEvents.playerSpawn.subscribe((ev) => {
  const p = ev.player;
  if (!ev.initialSpawn) return;
  if (!prop("anchor")) prop("anchor", JSON.stringify({ x: Math.floor(p.location.x) + 24, y: Math.floor(p.location.y), z: Math.floor(p.location.z) }));
  if (!p.hasTag("intro_done")) {
    p.addTag("intro_done");
    setStage(p, 1);
    playIntro(p);
    spawnNpcs(p);
    buildTemple(p);
  } else {
    spawnNpcs(p);
  }
});

// ---------------------------------------------------------------- fake players (NPCs)
function spawnNpcs(p) {
  const dim = p.dimension;
  NPC_NAMES.forEach((name, i) => {
    const tag = `npc_${name.toLowerCase()}`;
    if (world.getDimension("overworld").getEntities({ tags: [tag] }).length) return;
    const angle = (i / NPC_NAMES.length) * Math.PI * 2;
    try {
      const npc = dim.spawnEntity("minecraft:villager_v2", {
        x: p.location.x + Math.cos(angle) * 4,
        y: p.location.y,
        z: p.location.z + Math.sin(angle) * 4,
      });
      npc.nameTag = name;
      npc.addTag(NPC_TAG);
      npc.addTag(tag);
      npc.addTag(`home_${p.id}`);
    } catch (e) {
      console.warn("NPC spawn failed: " + e);
    }
  });
}

system.runInterval(() => {
  const dim = world.getDimension("overworld");
  for (const npc of dim.getEntities({ tags: [NPC_TAG] })) {
    if (Math.random() > 0.05) continue;
    const home = world.getAllPlayers().find((pl) => npc.hasTag(`home_${pl.id}`));
    if (!home) continue;
    const dx = (Math.random() * 2 - 1) * WANDER_RANGE;
    const dz = (Math.random() * 2 - 1) * WANDER_RANGE;
    npc.teleport({ x: home.location.x + dx, y: home.location.y, z: home.location.z + dz }, { dimension: dim });
  }
}, 40);

// If the player dies during the ritual, the soul wins. We handle it on respawn, when the player object is valid again.
world.afterEvents.playerSpawn.subscribe((ev) => {
  if (ev.initialSpawn) return;
  if (ev.player.hasTag("in_ritual")) soulWins(ev.player);
});

world.beforeEvents.chatSend.subscribe((ev) => {
  const msg = ev.message.toLowerCase();
  const name = NPC_NAMES.find((n) => msg.includes(n.toLowerCase()));
  if (!name) return;
  system.runTimeout(() => {
    const line = NPC_LINES[Math.floor(Math.random() * NPC_LINES.length)];
    world.sendMessage(`<${name}> ${line}`);
  }, 40);
});

// ---------------------------------------------------------------- temple: 1 real + 4 fake copies
function buildTemple(p) {
  const a = anchor();
  const dim = p.dimension;
  const spots = [
    { x: a.x, z: a.z, real: true },
    { x: a.x + 14, z: a.z, real: false },
    { x: a.x - 14, z: a.z, real: false },
    { x: a.x, z: a.z + 14, real: false },
    { x: a.x, z: a.z - 14, real: false },
  ];
  for (const s of spots) {
    try {
      dim.runCommand(`fill ${s.x - 3} ${a.y} ${s.z - 3} ${s.x + 3} ${a.y + 3} ${s.z + 3} minecraft:stone_bricks`);
      dim.runCommand(`setblock ${s.x} ${a.y} ${s.z} minecraft:${s.real ? "soul_soil" : "deepslate"}`);
    } catch (e) {
      console.warn("temple build failed: " + e);
    }
  }
  prop("realAltar", JSON.stringify({ x: a.x, y: a.y, z: a.z }));
}

// ---------------------------------------------------------------- biome tasks (45 s in each biome)
const biomeTimer = {};
system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 1) continue;
    const done = BIOME_TASKS.filter((t) => p.hasTag(`done_${t.biome}`)).length;
    if (done >= BIOME_TASKS.length) { setStage(p, 7); p.sendMessage("§eSab biome tasks complete! Ab asli temple dhundho (2 minute)."); title(p, "The temple", "Find the real one", 80); searchStart(p); continue; }
    // pick the current task: the first biome not done yet
    const cur = BIOME_TASKS.find((t) => !p.hasTag(`done_${t.biome}`));
    // detect the biome the player stands in
    for (const t of BIOME_TASKS) p.runCommand(`tag @s remove in_${t.biome}`);
    p.runCommand(`execute if biome ~ ~ ~ minecraft:${cur.biome} run tag @s add in_${cur.biome}`);
    const key = p.id;
    if (p.hasTag(`in_${cur.biome}`)) {
      biomeTimer[key] = (biomeTimer[key] || 0) + 1;
      p.onScreenDisplay.setActionBar(`§6${cur.biome}: ${Math.max(0, BIOME_SECONDS - biomeTimer[key])}s`);
      if (biomeTimer[key] >= BIOME_SECONDS) {
        p.addTag(`done_${cur.biome}`);
        biomeTimer[key] = 0;
        give(p, cur);
        sound(p, "random.levelup", 0.8, 1);
        p.sendMessage(`§a${cur.biome} task complete! Mila: §e${cur.name}§a - ${cur.lore}`);
      }
    }
  }
}, 20);

// ---------------------------------------------------------------- search for the real temple
let searchEnd = {};
function searchStart(p) { searchEnd[p.id] = system.currentTick + SEARCH_SECONDS * 20; }

system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 7) continue;
    const left = Math.max(0, Math.ceil((searchEnd[p.id] - system.currentTick) / 20));
    p.onScreenDisplay.setActionBar(`§cFind the real temple: ${left}s`);
    const real = JSON.parse(prop("realAltar") || "null");
    if (!real) continue;
    // standing on the real altar for 3 seconds counts as "found"
    const bx = Math.floor(p.location.x), bz = Math.floor(p.location.z);
    if (bx === real.x && bz === real.z && Math.abs(p.location.y - (real.y + 1)) < 1.5) {
      const n = (Number(p.getTags().find((t) => t.startsWith("found_n_"))?.slice(8)) || 0) + 1;
      for (const t of p.getTags()) if (t.startsWith("found_n_")) p.removeTag(t);
      p.addTag(`found_n_${n}`);
      if (n >= 3) { startRitual(p); }
    } else {
      for (const t of p.getTags()) if (t.startsWith("found_n_")) p.removeTag(t);
    }
    if (system.currentTick >= searchEnd[p.id]) {
      p.sendMessage("§cTime khatam! Temple ke copies badal gaye. Dobara dhundho.");
      sound(p, "random.anvil_land", 0.5, 0.5);
      buildTemple(p);
      searchStart(p);
    }
  }
}, 20);

// ---------------------------------------------------------------- ritual + fight with the cursed soul
function startRitual(p) {
  setStage(p, 8);
  p.addTag("in_ritual");
  title(p, "The ritual begins", "The soul wakes", 80);
  sound(p, "mob.wither.spawn", 0.9, 0.6);
  const real = JSON.parse(prop("realAltar"));
  const soul = p.dimension.spawnEntity("minecraft:husk", { x: real.x + 0.5, y: real.y + 1, z: real.z + 0.5 });
  soul.nameTag = "§4Cursed Soul";
  soul.addTag("cursed_soul");
  soul.addTag(`soul_of_${p.id}`);
  const hp = soul.getComponent("minecraft:health");
  if (hp) { hp.resetToMaxValue(); }
  p.sendMessage("§cLadai shuru! Soul ko haraao ya khud gir jao.");
}

world.afterEvents.entityDie.subscribe((ev) => {
  const dead = ev.deadEntity;
  if (!dead) return;
  if (dead.hasTag("cursed_soul")) {
    const owner = world.getAllPlayers().find((pl) => dead.hasTag(`soul_of_${pl.id}`));
    if (owner) playerWins(owner);
    return;
  }
});

function playerWins(p) {
  p.removeTag("in_ritual");
  setStage(p, 9);
  sound(p, "random.totem", 0.8, 1);
  world.getDimension("overworld").getEntities({ tags: [NPC_TAG] }).forEach((e) => e.remove());
  // a small piece of the soul is left in the ending title
  system.runTimeout(() => {
    title(p, "Chapter 2", "...a small hand, still warm...", 140);
    p.sendMessage("§dLadai jeet gaye. Ab asli kahani shuru hoti hai.");
  }, 60);
}

function soulWins(p) {
  p.removeTag("in_ritual");
  setStage(p, 9);
  const real = JSON.parse(prop("realAltar"));
  const child = p.dimension.spawnEntity("minecraft:zombie", { x: real.x + 0.5, y: real.y + 1, z: real.z + 0.5 });
  child.nameTag = "§5The Child";
  child.addTag("monster_child");
  sound(p, "mob.wither.death", 0.8, 0.5);
  world.getDimension("overworld").getEntities({ tags: [NPC_TAG] }).forEach((e) => e.remove());
  system.runTimeout(() => {
    title(p, "Chapter 2", "...the child looks up at you...", 140);
    p.sendMessage("§4Soul jeet gayi. Usne ek monster ko janm diya.");
  }, 60);
}
