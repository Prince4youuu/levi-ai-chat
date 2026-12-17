// THE CURSED SOUL - behaviour script (Minecraft Bedrock 1.26.70).
// Each biome has a challenge structure: a boss fight or a step puzzle. Background music follows the situation.
import { world, system, ItemStack } from "@minecraft/server";

const NPC_TAG = "npc_fake";
const NPC_NAMES = ["Aarav", "Mira", "Kabir", "Sana"];
const NPC_LINES = [
  "Bhai tu kidhar se aaya?",
  "Mujhe bhi ek mythical item mila tha, par kho gaya.",
  "Temple ke paas mat jaana, wahan kuch ajeeb hai.",
  "Kya tu real hai? Mujhe kabhi kabhi lagta hai ki main bhi nahi hoon.",
  "Arena mein pehle pillar ko dekho, phir baaki ko.",
];
const WANDER_RANGE = 7;

const DISCOVER_SECONDS = 60;  // stand in the biome this long to find its challenge
const SEARCH_SECONDS = 150;
const SEARCH_HOLD = 5;
const TEMPLE_COPIES = 6;

// Each biome: a challenge. kind "fight" spawns a boss; kind "puzzle" needs the pads stepped in order.
const BIOME_TASKS = [
  { biome: "plains", item: "minecraft:lantern", name: "Moonlit Lantern", lore: "Glows when someone lies to you.",
    kind: "puzzle", pad: "minecraft:gold_block", steps: 4, hint: "Gold pads ko order mein step karo: 1 se 4 tak, ghadi ki sui ki tarah." },
  { biome: "forest", item: "minecraft:bow", name: "Whisper Bow", lore: "Arrows remember where they were fired.",
    kind: "fight", mob: "minecraft:skeleton", boss: "§2Forest Wraith", hp: 40, hint: "Forest Wraith ko haraao." },
  { biome: "desert", item: "minecraft:clock", name: "Sand Hourglass", lore: "Time moves slower near the dead.",
    kind: "fight", mob: "minecraft:husk", boss: "§6Sand Mummy", hp: 50, hint: "Sand Mummy ne raasta roka hai." },
  { biome: "snowy_plains", item: "minecraft:blue_ice", name: "Frost Shard", lore: "Cold enough to keep a soul still.",
    kind: "puzzle", pad: "minecraft:packed_ice", steps: 5, hint: "Ice pads par 1 se 5 tak order mein chalo, galat step par reset." },
  { biome: "jungle", item: "minecraft:emerald", name: "Jungle Idol", lore: "Whispers the names of the fake ones.",
    kind: "puzzle", pad: "minecraft:emerald_block", steps: 4, hint: "Emerald pads par 1 se 4 tak order mein jao." },
  { biome: "swamp", item: "minecraft:fermented_spider_eye", name: "Swamp Charm", lore: "Smells like the truth.",
    kind: "fight", mob: "minecraft:witch", boss: "§5Swamp Witch", hp: 60, hint: "Swamp Witch ko haraao, woh bahut ghoomti hai." },
];

const SEARCH_STATE = new Map();
const DISCOVER = new Map();    // playerId -> seconds in biome
const CHALLENGE = new Map();   // playerId -> challenge state
const RITUAL = new Map();      // playerId -> { phase, tick }
const TRACK = new Map();       // playerId -> current music track

// ---------------------------------------------------------------- helpers
const prop = (k, v) => (v === undefined ? world.getDynamicProperty(k) : world.setDynamicProperty(k, v));
const stageOf = (p) => (p.hasTag("stage_chapter2") ? 9 : p.hasTag("stage_ritual") ? 8 : p.hasTag("stage_search") ? 7 : 1);
const setStage = (p, s) => { for (const t of p.getTags()) if (t.startsWith("stage_")) p.removeTag(t); p.addTag(`stage_${s}`); };
const title = (p, text, sub = "", stay = 60) =>
  p.onScreenDisplay.setTitle(text, { subtitle: sub, fadeInDuration: 12, stayDuration: stay, fadeOutDuration: 14 });
const sound = (p, id, vol = 0.8, pitch = 1) => p.playSound(id, { volume: vol, pitch });
const burst = (dim, loc, name) => dim.spawnParticle(name, loc);
const anchor = () => { const raw = prop("anchor"); return raw ? JSON.parse(raw) : { x: 0, y: 64, z: 0 }; };
const give = (p, def) => {
  const item = new ItemStack(def.item, 1);
  item.nameTag = def.name;
  item.setLore([def.lore]);
  p.getComponent("minecraft:inventory").container.addItem(item);
};

// Background music: switch track only when it changes, loop it forever.
function music(p, track) {
  if (TRACK.get(p.id) === track) return;
  TRACK.set(p.id, track);
  try {
    if (track) p.playMusic(track, { loop: true, volume: 0.6, fadeInTime: 1.5 });
    else p.stopMusic();
  } catch (e) { console.warn("music: " + e); }
}

// ---------------------------------------------------------------- intro
function playIntro(p) {
  const a = anchor();
  const cam = (x, y, z, fx, fy, fz) => {
    try { p.runCommand(`camera @s set minecraft:free ease 2 in_out_sine pos ${x} ${y} ${z} facing ${fx} ${fy} ${fz}`); } catch (e) { console.warn("camera: " + e); }
  };
  try { p.runCommand("camera @s fade time 0.5 1 0.5 color 0 0 0"); } catch (e) {}
  cam(a.x - 6, a.y + 8, a.z - 6, a.x, a.y + 1, a.z);
  system.runTimeout(() => { if (p.isValid()) cam(a.x + 8, a.y + 6, a.z - 2, a.x, a.y + 1, a.z); }, 240);
  system.runTimeout(() => { if (p.isValid()) cam(a.x, a.y + 4, a.z + 8, a.x, a.y + 1, a.z); }, 480);
  system.runTimeout(() => { if (p.isValid()) p.runCommand("camera @s clear"); }, 700);
  const frames = [
    { t: 40,  a: "A village. A temple." },
    { t: 170, a: "Inside the temple", b: "something has been sealed for a very long time" },
    { t: 320, a: "A girl touches the seal" },
    { t: 400, a: "The seal breaks", snd: ["random.anvil_land", 0.6, 0.6] },
    { t: 470, a: "The soul gets inside her", snd: ["mob.wither.spawn", 0.5, 0.7] },
    { t: 640, a: "THE CURSED SOUL", b: "Her soul is gone. Find it again.", snd: ["mob.wither.death", 0.7, 0.9] },
  ];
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
    if (f.snd) system.runTimeout(() => { if (p.isValid()) sound(p, f.snd[0], f.snd[1], f.snd[2]); }, f.t + f.a.length * 2);
  }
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
    if (p.isValid()) p.sendMessage("§7Tip: har biome mein ruko, uska challenge milega: boss ya puzzle.");
  }, 720);
}

// ---------------------------------------------------------------- spawn
world.afterEvents.playerSpawn.subscribe((ev) => {
  const p = ev.player;
  if (!ev.initialSpawn) {
    if (p.hasTag("in_ritual")) soulWins(p);
    return;
  }
  if (!prop("anchor")) prop("anchor", JSON.stringify({ x: Math.floor(p.location.x) + 26, y: Math.floor(p.location.y), z: Math.floor(p.location.z) }));
  if (!p.hasTag("intro_v2")) {
    p.addTag("intro_v2");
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
  const dim = world.getDimension("overworld");
  NPC_NAMES.forEach((name, i) => {
    const tag = `npc_${name.toLowerCase()}`;
    if (dim.getEntities({ tags: [tag] }).length) return;
    const angle = (i / NPC_NAMES.length) * Math.PI * 2;
    try {
      const npc = p.dimension.spawnEntity(`cursed:fake_${name.toLowerCase()}`, {
        x: p.location.x + Math.cos(angle) * 4, y: p.location.y, z: p.location.z + Math.sin(angle) * 4,
      });
      npc.nameTag = name;
      npc.addTag(NPC_TAG); npc.addTag(tag); npc.addTag(`home_${p.id}`);
    } catch (e) { console.warn("NPC spawn failed: " + e); }
  });
}

system.runInterval(() => {
  const dim = world.getDimension("overworld");
  for (const npc of dim.getEntities({ tags: [NPC_TAG] })) {
    if (Math.random() > 0.05) continue;
    const home = world.getAllPlayers().find((pl) => npc.hasTag(`home_${pl.id}`));
    if (!home) continue;
    const dx = (Math.random() * 2 - 1) * WANDER_RANGE, dz = (Math.random() * 2 - 1) * WANDER_RANGE;
    npc.teleport({ x: home.location.x + dx, y: home.location.y, z: home.location.z + dz }, { dimension: dim });
  }
}, 40);

world.afterEvents.chatSend.subscribe((ev) => {
  const msg = ev.message.toLowerCase();
  const name = NPC_NAMES.find((n) => msg.includes(n.toLowerCase()));
  if (!name) return;
  system.runTimeout(() => {
    const line = NPC_LINES[Math.floor(Math.random() * NPC_LINES.length)];
    world.sendMessage(`§7[${name}] §f${line}`);
  }, 60);
});

// ---------------------------------------------------------------- temple: 1 real + 5 fake copies
function buildTemple(p) {
  const a = anchor();
  const dim = p.dimension;
  const spots = [
    { x: a.x, z: a.z }, { x: a.x + 14, z: a.z }, { x: a.x - 14, z: a.z },
    { x: a.x, z: a.z + 14 }, { x: a.x, z: a.z - 14 }, { x: a.x + 14, z: a.z + 14 },
  ].slice(0, TEMPLE_COPIES);
  const pick = Math.floor(Math.random() * spots.length);
  spots.forEach((s, i) => { s.real = i === pick; });
  for (const s of spots) {
    try {
      dim.runCommand(`fill ${s.x - 3} ${a.y} ${s.z - 3} ${s.x + 3} ${a.y + 3} ${s.z + 3} minecraft:stone_bricks`);
      dim.runCommand(`setblock ${s.x} ${a.y} ${s.z} minecraft:${s.real ? "soul_soil" : "deepslate"}`);
    } catch (e) { console.warn("temple build failed: " + e); }
  }
  const real = spots.find((s) => s.real);
  prop("realAltar", JSON.stringify({ x: real.x, y: a.y, z: real.z }));
}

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

// ---------------------------------------------------------------- biome challenges
const currentTask = (p) => BIOME_TASKS.find((t) => !p.hasTag(`done_${t.biome}`));

// Build a small arena for the challenge, a few blocks away from the player, and return its centre.
function buildArena(p, task) {
  const dim = p.dimension;
  const cx = Math.floor(p.location.x) + 8, cy = Math.floor(p.location.y), cz = Math.floor(p.location.z) + 8;
  try {
    dim.runCommand(`fill ${cx - 5} ${cy - 1} ${cz - 5} ${cx + 5} ${cy - 1} ${cz + 5} minecraft:stone_bricks`);
    dim.runCommand(`fill ${cx - 5} ${cy} ${cz - 5} ${cx + 5} ${cy + 3} ${cz + 5} minecraft:air`);
    dim.runCommand(`fill ${cx - 5} ${cy - 1} ${cz - 5} ${cx - 5} ${cy + 2} ${cz - 5} minecraft:mossy_stone_bricks`);
    dim.runCommand(`fill ${cx + 5} ${cy - 1} ${cz + 5} ${cx + 5} ${cy + 2} ${cz + 5} minecraft:mossy_stone_bricks`);
  } catch (e) { console.warn("arena: " + e); }
  return { cx, cy, cz };
}

function startChallenge(p, task) {
  const arena = buildArena(p, task);
  const st = { biome: task.biome, kind: task.kind, arena, step: 0, done: false, tick: 0 };
  CHALLENGE.set(p.id, st);
  title(p, task.boss || "Puzzle", task.hint, 100);
  sound(p, "mob.wither.ambient", 0.8, 0.7);
  music(p, task.kind === "fight" ? "cursed.bgm.battle" : "cursed.bgm.calm");
  if (task.kind === "fight") {
    const boss = p.dimension.spawnEntity(task.mob, { x: arena.cx + 0.5, y: arena.cy, z: arena.cz + 0.5 });
    boss.nameTag = task.boss;
    boss.addTag("challenge_boss");
    boss.addTag(`boss_of_${p.id}`);
    boss.addEffect("minecraft:strength", 20 * 60 * 5, { amplifier: 1, showParticles: false });
    const hp = boss.getComponent("minecraft:health");
    if (hp) hp.resetToMaxValue();
  } else {
    // puzzle pads: a ring of pads, stepped in order 1..N. Pads are in a circle around the centre.
    st.pads = [];
    for (let i = 0; i < task.steps; i++) {
      const a = (i / task.steps) * Math.PI * 2;
      st.pads.push({ x: arena.cx + Math.round(Math.cos(a) * 3), z: arena.cz + Math.round(Math.sin(a) * 3) });
    }
    for (const pad of st.pads) {
      try { p.dimension.runCommand(`setblock ${pad.x} ${arena.cy - 1} ${pad.z} ${task.pad}`); } catch (e) { console.warn("pad: " + e); }
    }
  }
}

function endChallenge(p, task) {
  const st = CHALLENGE.get(p.id);
  if (st) CHALLENGE.delete(p.id);
  p.addTag(`done_${task.biome}`);
  give(p, task);
  sound(p, "random.levelup", 0.8, 1);
  title(p, task.name, task.lore, 80);
  p.sendMessage(`§a${task.biome} challenge complete! Mila: §e${task.name}`);
  music(p, "");
}

// Checks run every 10 ticks for the current challenge.
system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 1) continue;
    const task = currentTask(p);
    if (!task) {
      setStage(p, 7);
      p.sendMessage("§eSab biome challenges complete! Ab asli temple dhundho (150 second).");
      title(p, "The temple", "Find the real one", 80);
      sound(p, "random.levelup", 0.6, 0.9);
      SEARCH_STATE.set(p.id, { endTick: system.currentTick + SEARCH_SECONDS * 20, hold: 0 });
      music(p, "cursed.bgm.calm");
      continue;
    }
    const st = CHALLENGE.get(p.id);
    if (st && st.biome === task.biome) {
      // puzzle: check the pad under the player
      if (st.kind === "puzzle" && st.pads) {
        const below = { x: Math.floor(p.location.x), y: Math.floor(p.location.y) - 1, z: Math.floor(p.location.z) };
        const block = p.dimension.getBlock(below);
        const onPad = st.pads.findIndex((pd) => pd.x === below.x && pd.z === below.z);
        if (onPad >= 0 && block && block.typeId === task.pad) {
          if (onPad === st.step) {
            st.step += 1;
            sound(p, "random.orb", 0.7, 1 + st.step * 0.1);
            p.onScreenDisplay.setActionBar(`§aPad ${st.step}/${task.steps}`);
            if (st.step >= task.steps) endChallenge(p, task);
          } else if (onPad !== st.step - 1) {
            st.step = 0;
            sound(p, "random.break", 0.6, 0.8);
            p.onScreenDisplay.setActionBar("§cGalat pad! Phir se 1 se shuru.");
          }
        }
      } else if (st.kind === "fight") {
        p.onScreenDisplay.setActionBar(`§cBoss: ${task.boss}`);
      }
      continue;
    }
    // no active challenge yet: stay in the biome to find the challenge
    for (const t of BIOME_TASKS) p.runCommand(`tag @s remove in_${t.biome}`);
    p.runCommand(`execute if biome ~ ~ ~ minecraft:${task.biome} run tag @s add in_${task.biome}`);
    if (p.hasTag(`in_${task.biome}`)) {
      const secs = (DISCOVER.get(p.id) || 0) + 1;
      DISCOVER.set(p.id, secs);
      music(p, "cursed.bgm.calm");
      p.onScreenDisplay.setActionBar(`§6${task.biome}: challenge dhoondho ${Math.max(0, DISCOVER_SECONDS - secs)}s`);
      if (secs >= DISCOVER_SECONDS) { DISCOVER.delete(p.id); startChallenge(p, task); }
    } else {
      DISCOVER.delete(p.id);
    }
  }
}, 20);

// Boss deaths finish fight challenges.
world.afterEvents.entityDie.subscribe((ev) => {
  const dead = ev.deadEntity;
  if (!dead) return;
  if (dead.hasTag("challenge_boss")) {
    const ownerTag = dead.getTags().find((t) => t.startsWith("boss_of_"));
    const owner = ownerTag && world.getAllPlayers().find((pl) => pl.id === ownerTag.slice(8));
    const task = owner && BIOME_TASKS.find((t) => t.kind === "fight" && t.boss && CHALLENGE.get(owner.id)?.biome === t.biome);
    if (owner && task) endChallenge(owner, task);
    return;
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

// A boss that dies or despawns by the player leaving the arena is simply left; the player can come back.
// If the player dies during a challenge, the challenge resets.
world.afterEvents.playerSpawn.subscribe((ev) => {
  if (ev.initialSpawn) return;
  CHALLENGE.delete(ev.player.id);
  for (const e of world.getDimension("overworld").getEntities({ tags: [`boss_of_${ev.player.id}`] })) e.remove();
});

// ---------------------------------------------------------------- search for the real temple
system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 7) continue;
    const s = SEARCH_STATE.get(p.id);
    if (!s) continue;
    const left = Math.max(0, Math.ceil((s.endTick - system.currentTick) / 20));
    const raw = prop("realAltar");
    if (!raw) continue;
    const real = JSON.parse(raw);
    const onReal = Math.floor(p.location.x) === real.x && Math.floor(p.location.z) === real.z && Math.abs(p.location.y - (real.y + 1)) < 1.5;
    if (onReal) {
      s.hold += 1;
      p.onScreenDisplay.setActionBar(`§bReal altar! Hold ${Math.max(0, SEARCH_HOLD - s.hold)}s`);
      if (s.hold >= SEARCH_HOLD) { SEARCH_STATE.delete(p.id); startRitual(p); continue; }
    } else {
      s.hold = 0;
      p.onScreenDisplay.setActionBar(`§cFind the real temple: ${left}s`);
    }
    if (system.currentTick >= s.endTick) {
      p.sendMessage("§cTime khatam! Temple ke copies badal gaye. Dobara dhundho.");
      sound(p, "random.anvil_land", 0.5, 0.5);
      buildTemple(p);
      SEARCH_STATE.set(p.id, { endTick: system.currentTick + SEARCH_SECONDS * 20, hold: 0 });
    }
  }
}, 20);

// ---------------------------------------------------------------- ritual + 3-phase fight
function startRitual(p) {
  setStage(p, 8);
  p.addTag("in_ritual");
  title(p, "The ritual begins", "The soul wakes", 80);
  sound(p, "mob.wither.spawn", 0.9, 0.6);
  music(p, "cursed.bgm.ritual");
  const real = JSON.parse(prop("realAltar"));
  const soul = p.dimension.spawnEntity("minecraft:husk", { x: real.x + 0.5, y: real.y + 1, z: real.z + 0.5 });
  soul.nameTag = "§4Cursed Soul";
  soul.addTag("cursed_soul");
  soul.addTag(`soul_of_${p.id}`);
  soul.addEffect("minecraft:resistance", 20 * 60 * 10, { amplifier: 1, showParticles: false });
  soul.addEffect("minecraft:strength", 20 * 60 * 10, { amplifier: 1, showParticles: false });
  RITUAL.set(p.id, { phase: 1, tick: 0 });
  p.sendMessage("§cLadai shuru! Phase 1: Soul. Half health par woh Echoes bulayega.");
}

system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    const r = RITUAL.get(p.id);
    if (!r) continue;
    const s = p.dimension.getEntities({ tags: [`soul_of_${p.id}`] })[0];
    if (!s) continue;
    r.tick += 1;
    const n = r.phase === 1 ? 6 : r.phase === 2 ? 10 : 14;
    for (let i = 0; i < n; i++) {
      const a = r.tick * 0.2 + (i / n) * Math.PI * 2;
      burst(s.dimension, { x: s.location.x + Math.cos(a) * 1.6, y: s.location.y + 1, z: s.location.z + Math.sin(a) * 1.6 }, "minecraft:soul_particle");
    }
    const hp = s.getComponent("minecraft:health");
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
  RITUAL.delete(p.id);
  setStage(p, 9);
  sound(p, "random.totem", 0.8, 1);
  despawnNpcs();
  for (let i = 0; i < 20; i++) {
    system.runTimeout(() => {
      if (!p.isValid()) return;
      const a = (i / 20) * Math.PI * 2;
      burst(p.dimension, { x: p.location.x + Math.cos(a) * 3, y: p.location.y + 1.5, z: p.location.z + Math.sin(a) * 3 }, "minecraft:totem_particle");
    }, i * 2);
  }
  system.runTimeout(() => {
    if (!p.isValid()) return;
    music(p, "");
    title(p, "Chapter 2", "...a small hand, still warm...", 140);
    p.sendMessage("§dLadai jeet gaye. Ab asli kahani shuru hoti hai.");
  }, 60);
}

function soulWins(p) {
  p.removeTag("in_ritual");
  RITUAL.delete(p.id);
  setStage(p, 9);
  const real = JSON.parse(prop("realAltar"));
  const child = p.dimension.spawnEntity("minecraft:zombie", { x: real.x + 0.5, y: real.y + 1, z: real.z + 0.5 });
  child.nameTag = "§5The Child";
  child.addTag("monster_child");
  sound(p, "mob.wither.death", 0.8, 0.5);
  despawnNpcs();
  system.runTimeout(() => {
    if (!p.isValid()) return;
    music(p, "");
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
