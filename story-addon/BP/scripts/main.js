// THE CURSED SOUL - behaviour script (Minecraft Bedrock 1.26.70).
// Harder tasks, a typewriter intro, particle animations and a 3-phase ritual fight.
// Progress lives in player tags, in-memory maps (per session) and one world property (temple anchor).
import { world, system, ItemStack } from "@minecraft/server";

const NPC_TAG = "npc_fake";
const NPC_NAMES = ["Aarav", "Mira", "Kabir", "Sana"];
const NPC_LINES = [
  "Bhai tu kidhar se aaya?",
  "Mujhe bhi ek mythical item mila tha, par kho gaya.",
  "Temple ke paas mat jaana, wahan kuch ajeeb hai.",
  "Kya tu real hai? Mujhe kabhi kabhi lagta hai ki main bhi nahi hoon.",
  "Usne kaha tha 5 mobs maaro, maine 4 maare aur ruk gaya.",
];
const WANDER_RANGE = 7;

// Harder tasks: 90 s standing in the biome AND 5 hostile kills there. Leaving the biome resets the timer.
const BIOME_SECONDS = 90;
const BIOME_KILLS = 5;
const BIOME_TASKS = [
  { biome: "plains",       item: "minecraft:lantern",              name: "Moonlit Lantern", lore: "Glows when someone lies to you." },
  { biome: "forest",       item: "minecraft:bow",                  name: "Whisper Bow",     lore: "Arrows remember where they were fired." },
  { biome: "desert",       item: "minecraft:clock",                name: "Sand Hourglass",  lore: "Time moves slower near the dead." },
  { biome: "snowy_plains", item: "minecraft:blue_ice",             name: "Frost Shard",     lore: "Cold enough to keep a soul still." },
  { biome: "jungle",       item: "minecraft:emerald",              name: "Jungle Idol",     lore: "Whispers the names of the fake ones." },
  { biome: "swamp",        item: "minecraft:fermented_spider_eye", name: "Swamp Charm",     lore: "Smells like the truth." },
];

const SEARCH_SECONDS = 150;   // time to find the real temple
const SEARCH_HOLD = 5;        // stand on the real altar this many seconds
const TEMPLE_COPIES = 6;      // total altars: 1 real + 5 fake

// per-session state (reset when the world reloads, which is fine for a story)
const biomeProgress = new Map(); // playerId -> { seconds, kills }
const searchState = new Map();   // playerId -> { endTick, hold }
const ritualState = new Map();   // playerId -> { phase, tick }

// ---------------------------------------------------------------- helpers
const prop = (k, v) => (v === undefined ? world.getDynamicProperty(k) : world.setDynamicProperty(k, v));
const stageOf = (p) => (p.hasTag("stage_chapter2") ? 9 : p.hasTag("stage_ritual") ? 8 : p.hasTag("stage_search") ? 7 : 1);
const setStage = (p, s) => {
  for (const t of p.getTags()) if (t.startsWith("stage_")) p.removeTag(t);
  p.addTag(`stage_${s}`);
};
const title = (p, text, sub = "", stay = 60) =>
  p.onScreenDisplay.setTitle(text, { subtitle: sub, fadeInDuration: 12, stayDuration: stay, fadeOutDuration: 14 });
const sound = (p, id, vol = 0.8, pitch = 1) => p.playSound(id, { volume: vol, pitch });
const burst = (dim, loc, name) => dim.spawnParticle(name, loc);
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

// ---------------------------------------------------------------- intro: typewriter titles, synced sounds, particle beats
function playIntro(p) {
  const frames = [
    { t: 40,  a: "A village. A temple." },
    { t: 170, a: "Inside the temple", b: "something has been sealed for a very long time" },
    { t: 320, a: "A girl touches the seal" },
    { t: 400, a: "The seal breaks", snd: ["random.anvil_land", 0.6, 0.6] },
    { t: 470, a: "The soul gets inside her", snd: ["mob.wither.spawn", 0.5, 0.7] },
    { t: 640, a: "THE CURSED SOUL", b: "Her soul is gone. Find it again.", snd: ["mob.wither.death", 0.7, 0.9] },
  ];
  // typewriter: reveal the title one character every 2 ticks, with a soft click every 3 letters
  const typed = (text, startTick, sub) => {
    for (let i = 1; i <= text.length; i++) {
      system.runTimeout(() => {
        if (!p.isValid()) return;
        p.onScreenDisplay.setTitle(text.slice(0, i), { subtitle: sub || "", fadeInDuration: 0, stayDuration: 20, fadeOutDuration: 0 });
        if (i % 3 === 0) sound(p, "random.click", 0.25, 1.6);
      }, startTick + i * 2);
    }
  };
  for (const f of frames) {
    typed(f.a, f.t, f.b);
    if (f.snd) {
      system.runTimeout(() => { if (p.isValid()) sound(p, f.snd[0], f.snd[1], f.snd[2]); }, f.t + f.a.length * 2);
    }
  }
  // particle beats at the seal break and the soul entering
  for (const beat of [400, 470]) {
    system.runTimeout(() => {
      if (!p.isValid()) return;
      for (let i = 0; i < 8; i++) {
        const a = (i / 8) * Math.PI * 2;
        burst(p.dimension, { x: p.location.x + Math.cos(a) * 2, y: p.location.y + 1, z: p.location.z + Math.sin(a) * 2 }, "minecraft:soul_particle");
      }
    }, beat);
  }
  system.runTimeout(() => {
    if (p.isValid()) p.sendMessage("§7Tip: village ke NPCs se baat karo. Har biome mein 90 second ruko aur 5 mobs maaro.");
  }, 720);
}

// ---------------------------------------------------------------- spawn
world.afterEvents.playerSpawn.subscribe((ev) => {
  const p = ev.player;
  if (!ev.initialSpawn) return;
  if (!prop("anchor")) prop("anchor", JSON.stringify({ x: Math.floor(p.location.x) + 26, y: Math.floor(p.location.y), z: Math.floor(p.location.z) }));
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

// if the player dies during the ritual, the soul wins. Handled on respawn, when the player object is valid again.
world.afterEvents.playerSpawn.subscribe((ev) => {
  if (ev.initialSpawn) return;
  if (ev.player.hasTag("in_ritual")) soulWins(ev.player);
});

// ---------------------------------------------------------------- fake players (NPCs)
function spawnNpcs(p) {
  const dim = world.getDimension("overworld");
  NPC_NAMES.forEach((name, i) => {
    const tag = `npc_${name.toLowerCase()}`;
    if (dim.getEntities({ tags: [tag] }).length) return;
    const angle = (i / NPC_NAMES.length) * Math.PI * 2;
    try {
      const npc = p.dimension.spawnEntity("minecraft:villager_v2", {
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

world.beforeEvents.chatSend.subscribe((ev) => {
  const msg = ev.message.toLowerCase();
  const name = NPC_NAMES.find((n) => msg.includes(n.toLowerCase()));
  if (!name) return;
  system.runTimeout(() => {
    const line = NPC_LINES[Math.floor(Math.random() * NPC_LINES.length)];
    world.sendMessage(`<${name}> ${line}`);
  }, 40);
});

// ---------------------------------------------------------------- temple: 1 real + 5 fake copies
function buildTemple(p) {
  const a = anchor();
  const dim = p.dimension;
  const spots = [
    { x: a.x, z: a.z },
    { x: a.x + 14, z: a.z },
    { x: a.x - 14, z: a.z },
    { x: a.x, z: a.z + 14 },
    { x: a.x, z: a.z - 14 },
    { x: a.x + 14, z: a.z + 14 },
  ].slice(0, TEMPLE_COPIES);
  // the real one moves to a random copy every time the temple is rebuilt
  const pick = Math.floor(Math.random() * spots.length);
  spots.forEach((s, i) => { s.real = i === pick; });
  for (const s of spots) {
    try {
      dim.runCommand(`fill ${s.x - 3} ${a.y} ${s.z - 3} ${s.x + 3} ${a.y + 3} ${s.z + 3} minecraft:stone_bricks`);
      dim.runCommand(`setblock ${s.x} ${a.y} ${s.z} minecraft:${s.real ? "soul_soil" : "deepslate"}`);
    } catch (e) {
      console.warn("temple build failed: " + e);
    }
  }
  const real = spots.find((s) => s.real);
  prop("realAltar", JSON.stringify({ x: real.x, y: a.y, z: real.z }));
}

// The real altar whispers: a faint soul particle every second, so careful players can spot it.
system.runInterval(() => {
  const raw = prop("realAltar");
  if (!raw) return;
  const real = JSON.parse(raw);
  const dim = world.getDimension("overworld");
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 7) continue;
    if (Math.abs(p.location.x - real.x) > 40 || Math.abs(p.location.z - real.z) > 40) continue;
    burst(dim, { x: real.x + 0.5, y: real.y + 1.2, z: real.z + 0.5 }, "minecraft:soul_particle");
  }
}, 20);

// ---------------------------------------------------------------- biome tasks
const currentTask = (p) => BIOME_TASKS.find((t) => !p.hasTag(`done_${t.biome}`));

system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 1) continue;
    const cur = currentTask(p);
    if (!cur) {
      setStage(p, 7);
      p.sendMessage("§eSab biome tasks complete! Ab asli temple dhundho (150 second).");
      title(p, "The temple", "Find the real one", 80);
      sound(p, "random.levelup", 0.6, 0.9);
      searchState.set(p.id, { endTick: system.currentTick + SEARCH_SECONDS * 20, hold: 0 });
      continue;
    }
    // is the player inside the current biome?
    for (const t of BIOME_TASKS) p.runCommand(`tag @s remove in_${t.biome}`);
    p.runCommand(`execute if biome ~ ~ ~ minecraft:${cur.biome} run tag @s add in_${cur.biome}`);
    const inside = p.hasTag(`in_${cur.biome}`);
    const st = biomeProgress.get(p.id) || { seconds: 0, kills: 0 };
    if (!inside) {
      if (st.seconds > 0 || st.kills > 0) p.onScreenDisplay.setActionBar(`§c${cur.biome}: biome se bahar! Timer reset.`);
      biomeProgress.set(p.id, { seconds: 0, kills: 0 });
      continue;
    }
    st.seconds += 1;
    biomeProgress.set(p.id, st);
    const left = Math.max(0, BIOME_SECONDS - st.seconds);
    const killsLeft = Math.max(0, BIOME_KILLS - st.kills);
    p.onScreenDisplay.setActionBar(`§6${cur.biome}  ${left}s  |  ${killsLeft} kills left`);
    if (st.seconds >= BIOME_SECONDS && st.kills >= BIOME_KILLS) {
      p.addTag(`done_${cur.biome}`);
      biomeProgress.delete(p.id);
      give(p, cur);
      sound(p, "random.levelup", 0.8, 1);
      title(p, cur.name, cur.lore, 60);
      p.sendMessage(`§a${cur.biome} task complete! Mila: §e${cur.name}`);
    }
  }
}, 20);

// ---------------------------------------------------------------- deaths: kills for biome tasks, ritual outcome
world.afterEvents.entityDie.subscribe((ev) => {
  const dead = ev.deadEntity;
  if (!dead) return;
  const killer = ev.damageSource?.damagingEntity;

  // a hostile mob killed by a player counts for the current biome task
  if (killer && killer.typeId === "minecraft:player" && !dead.hasTag(NPC_TAG) && !dead.hasTag("cursed_soul") && dead.typeId !== "minecraft:player") {
    const st = biomeProgress.get(killer.id);
    if (st) { st.kills += 1; biomeProgress.set(killer.id, st); }
  }

  if (dead.hasTag("cursed_soul")) {
    const ownerTag = dead.getTags().find((t) => t.startsWith("soul_of_"));
    if (ownerTag) {
      const id = ownerTag.slice(8);
      for (const e of world.getDimension("overworld").getEntities({ tags: [`echo_of_${id}`] })) e.remove();
      const owner = world.getAllPlayers().find((pl) => pl.id === id);
      if (owner) playerWins(owner);
    }
  }
});

// ---------------------------------------------------------------- search for the real temple
system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 7) continue;
    const s = searchState.get(p.id);
    if (!s) continue;
    const left = Math.max(0, Math.ceil((s.endTick - system.currentTick) / 20));
    const raw = prop("realAltar");
    if (!raw) continue;
    const real = JSON.parse(raw);
    const onReal = Math.floor(p.location.x) === real.x && Math.floor(p.location.z) === real.z && Math.abs(p.location.y - (real.y + 1)) < 1.5;
    if (onReal) {
      s.hold += 1;
      p.onScreenDisplay.setActionBar(`§bReal altar! Hold ${Math.max(0, SEARCH_HOLD - s.hold)}s`);
      if (s.hold >= SEARCH_HOLD) { searchState.delete(p.id); startRitual(p); continue; }
    } else {
      s.hold = 0;
      p.onScreenDisplay.setActionBar(`§cFind the real temple: ${left}s`);
    }
    if (system.currentTick >= s.endTick) {
      p.sendMessage("§cTime khatam! Temple ke copies badal gaye. Dobara dhundho.");
      sound(p, "random.anvil_land", 0.5, 0.5);
      buildTemple(p);
      searchState.set(p.id, { endTick: system.currentTick + SEARCH_SECONDS * 20, hold: 0 });
    }
  }
}, 20);

// ---------------------------------------------------------------- ritual + 3-phase fight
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
  soul.addEffect("minecraft:resistance", 20 * 60 * 10, { amplifier: 1, showParticles: false });
  soul.addEffect("minecraft:strength", 20 * 60 * 10, { amplifier: 1, showParticles: false });
  ritualState.set(p.id, { phase: 1, tick: 0 });
  p.sendMessage("§cLadai shuru! Phase 1: Soul. Half health par woh Echoes bulayega.");
}

// Ritual animation: a spinning ring of soul particles around the soul. More rings in later phases.
system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    const r = ritualState.get(p.id);
    if (!r) continue;
    const s = p.dimension.getEntities({ tags: [`soul_of_${p.id}`] })[0];
    if (!s) continue; // soul is gone; the death handler decides the result
    r.tick += 1;
    const n = r.phase === 1 ? 6 : r.phase === 2 ? 10 : 14;
    for (let i = 0; i < n; i++) {
      const a = r.tick * 0.2 + (i / n) * Math.PI * 2;
      burst(s.dimension, { x: s.location.x + Math.cos(a) * 1.6, y: s.location.y + 1, z: s.location.z + Math.sin(a) * 1.6 }, "minecraft:soul_particle");
    }
    const hp = s.getComponent("minecraft:health");
    // phase 2 at half health: summon 2 echoes once
    if (hp && r.phase === 1 && hp.currentValue <= hp.defaultValue / 2) {
      r.phase = 2;
      p.sendMessage("§dPhase 2: Echoes aa gaye!");
      sound(p, "mob.wither.ambient", 0.8, 0.5);
      for (let k = 0; k < 2; k++) {
        const e = s.dimension.spawnEntity("minecraft:zombie", { x: s.location.x + (k ? 2 : -2), y: s.location.y, z: s.location.z });
        e.nameTag = "§7Echo";
        e.addTag("echo");
        e.addTag(`echo_of_${p.id}`);
      }
    }
    // phase 3 at 20% health: the soul fights its last fight
    if (hp && r.phase === 2 && hp.currentValue <= hp.defaultValue * 0.2) {
      r.phase = 3;
      p.sendMessage("§4Phase 3: Soul aakhri baar utha!");
      sound(p, "mob.wither.shoot", 0.9, 0.6);
    }
  }
}, 4);

// ---------------------------------------------------------------- endings
function playerWins(p) {
  p.removeTag("in_ritual");
  ritualState.delete(p.id);
  setStage(p, 9);
  sound(p, "random.totem", 0.8, 1);
  despawnNpcs();
  // celebration ring of totem particles, then chapter 2 with the small fragment of the soul
  for (let i = 0; i < 20; i++) {
    system.runTimeout(() => {
      if (!p.isValid()) return;
      const a = (i / 20) * Math.PI * 2;
      burst(p.dimension, { x: p.location.x + Math.cos(a) * 3, y: p.location.y + 1.5, z: p.location.z + Math.sin(a) * 3 }, "minecraft:totem_particle");
    }, i * 2);
  }
  system.runTimeout(() => {
    if (!p.isValid()) return;
    title(p, "Chapter 2", "...a small hand, still warm...", 140);
    p.sendMessage("§dLadai jeet gaye. Ab asli kahani shuru hoti hai.");
  }, 60);
}

function soulWins(p) {
  p.removeTag("in_ritual");
  ritualState.delete(p.id);
  setStage(p, 9);
  const real = JSON.parse(prop("realAltar"));
  const child = p.dimension.spawnEntity("minecraft:zombie", { x: real.x + 0.5, y: real.y + 1, z: real.z + 0.5 });
  child.nameTag = "§5The Child";
  child.addTag("monster_child");
  sound(p, "mob.wither.death", 0.8, 0.5);
  despawnNpcs();
  system.runTimeout(() => {
    if (!p.isValid()) return;
    title(p, "Chapter 2", "...the child looks up at you...", 140);
    p.sendMessage("§4Soul jeet gayi. Usne ek monster ko janm diya.");
  }, 60);
}

function despawnNpcs() {
  const dim = world.getDimension("overworld");
  for (const e of dim.getEntities({ tags: [NPC_TAG] })) {
    burst(dim, e.location, "minecraft:explosion_emitter");
    e.remove();
  }
}
