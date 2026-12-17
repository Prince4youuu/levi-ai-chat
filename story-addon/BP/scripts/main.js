// THE CURSED SOUL - behaviour script (Minecraft Bedrock 1.26.70).
// Enable Cheats in the world settings: camera and biome checks use commands.
import { world, system, ItemStack, BlockVolume } from "@minecraft/server";

const NPC_TAG = "npc_fake";
const NPCS = [
  { id: "ash", name: "Ash", type: "cursed:fake_ash" },
  { id: "rowan", name: "Rowan", type: "cursed:fake_rowan" },
  { id: "ivy", name: "Ivy", type: "cursed:fake_ivy" },
  { id: "finn", name: "Finn", type: "cursed:fake_finn" },
];
const NPC_LINES = [
  "Have you found the shrine yet?",
  "I lost my lantern somewhere near the altar.",
  "Do not go to the altar alone at night.",
  "Are you real? Sometimes I doubt that I am.",
  "The first pad is always the hardest one.",
  "The village well still works. Nobody drinks from it.",
];
const WANDER_RANGE = 7;
const DISCOVER_SECONDS = 60;
const SEARCH_SECONDS = 150;
const SEARCH_HOLD = 5;
const SHRINE_COPIES = 6;

// Each biome has one challenge: a boss fight or a pad puzzle.
const BIOME_TASKS = [
  { biome: "plains", item: "minecraft:lantern", name: "Moonlit Lantern", lore: "Glows when someone lies to you.",
    kind: "puzzle", pad: "minecraft:gold_block", steps: 4, hint: "Step on the gold pads in order: 1 to 4." },
  { biome: "forest", item: "minecraft:bow", name: "Whisper Bow", lore: "Arrows remember where they were fired.",
    kind: "fight", mob: "minecraft:skeleton", boss: "§2Forest Wraith", hint: "Defeat the Forest Wraith." },
  { biome: "desert", item: "minecraft:clock", name: "Sand Hourglass", lore: "Time moves slower near the dead.",
    kind: "fight", mob: "minecraft:husk", boss: "§6Sand Mummy", hint: "The Sand Mummy blocks the way." },
  { biome: "snowy_plains", item: "minecraft:blue_ice", name: "Frost Shard", lore: "Cold enough to keep a soul still.",
    kind: "puzzle", pad: "minecraft:packed_ice", steps: 5, hint: "Step on the ice pads in order: 1 to 5. A wrong step resets you." },
  { biome: "jungle", item: "minecraft:emerald", name: "Jungle Idol", lore: "Whispers the names of the fake ones.",
    kind: "puzzle", pad: "minecraft:emerald_block", steps: 4, hint: "Step on the emerald pads in order: 1 to 4." },
  { biome: "swamp", item: "minecraft:fermented_spider_eye", name: "Swamp Charm", lore: "Smells like the truth.",
    kind: "fight", mob: "minecraft:witch", boss: "§5Swamp Witch", hint: "Defeat the Swamp Witch." },
];

const SEARCH_STATE = new Map();
const DISCOVER = new Map();
const CHALLENGE = new Map();
const RITUAL = new Map();
const TRACK = new Map();

// ---------------------------------------------------------------- helpers
const prop = (k, v) => (v === undefined ? world.getDynamicProperty(k) : world.setDynamicProperty(k, v));
const stageOf = (p) => (p.hasTag("stage_chapter2") ? 9 : p.hasTag("stage_ritual") ? 8 : p.hasTag("stage_search") ? 7 : 1);
const setStage = (p, s) => { for (const t of p.getTags()) if (t.startsWith("stage_")) p.removeTag(t); p.addTag(`stage_${s}`); };
const title = (p, text, sub = "", stay = 60) =>
  p.onScreenDisplay.setTitle(text, { subtitle: sub, fadeInDuration: 12, stayDuration: stay, fadeOutDuration: 14 });
const sound = (p, id, vol = 0.8, pitch = 1) => { try { p.playSound(id, { volume: vol, pitch }); } catch (e) {} };
const particle = (dim, loc, name) => { try { dim.spawnParticle(name, loc); } catch (e) {} };
const anchor = () => { const raw = prop("anchor"); return raw ? JSON.parse(raw) : { x: 0, y: 64, z: 0 }; };
const give = (p, def) => {
  const item = new ItemStack(def.item, 1);
  item.nameTag = def.name;
  item.setLore([def.lore]);
  p.getComponent("minecraft:inventory").container.addItem(item);
};

// Fill a box of blocks through the block API. This works even when cheats are off.
function fillBox(dim, x1, y1, z1, x2, y2, z2, type) {
  const lo = { x: Math.min(x1, x2), y: Math.min(y1, y2), z: Math.min(z1, z2) };
  const hi = { x: Math.max(x1, x2), y: Math.max(y1, y2), z: Math.max(z1, z2) };
  try { dim.fillBlocks(new BlockVolume(lo, hi), type); return; } catch (e) {}
  for (let x = lo.x; x <= hi.x; x++)
    for (let y = lo.y; y <= hi.y; y++)
      for (let z = lo.z; z <= hi.z; z++) {
        const b = dim.getBlock({ x, y, z });
        if (b) b.setType(type);
      }
}
const setBlock = (dim, x, y, z, type) => { const b = dim.getBlock({ x, y, z }); if (b) b.setType(type); };

function music(p, track) {
  if (TRACK.get(p.id) === track) return;
  TRACK.set(p.id, track);
  try {
    if (track) p.playMusic(track, { loop: true, volume: 0.6, fadeInTime: 1.5 });
    else p.stopMusic();
  } catch (e) { console.warn("music: " + e); }
}

// ---------------------------------------------------------------- intro cutscene
function playIntro(p) {
  // No camera commands: they need Cheats and can leave the view stuck. Blindness and slowness are plain effects.
  try {
    p.addEffect("minecraft:blindness", 60, { amplifier: 0, showParticles: false });
    p.addEffect("minecraft:slowness", 680, { amplifier: 10, showParticles: false });
  } catch (e) {}

  const frames = [
    { t: 40, a: "A quiet village." },
    { t: 170, a: "Inside the shrine", b: "something has been sealed for a very long time" },
    { t: 320, a: "A girl touches the seal" },
    { t: 400, a: "The seal breaks", snd: ["random.anvil_land", 0.6, 0.6] },
    { t: 470, a: "The soul enters her", snd: ["mob.wither.spawn", 0.5, 0.7] },
    { t: 640, a: "THE CURSED SOUL", b: "She is gone. Find her again.", snd: ["mob.wither.death", 0.7, 0.9] },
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
        const ang = (i / 8) * Math.PI * 2;
        particle(p.dimension, { x: p.location.x + Math.cos(ang) * 2, y: p.location.y + 1, z: p.location.z + Math.sin(ang) * 2 }, "minecraft:soul_particle");
      }
    }, beat);
  }
  system.runTimeout(() => {
    if (!p.isValid()) return;
    try { p.removeEffect("minecraft:slowness"); } catch (e) {}
    p.onScreenDisplay.setTitle(" ", { subtitle: " ", fadeInDuration: 0, stayDuration: 1, fadeOutDuration: 0 });
    p.sendMessage("§7Stand in each biome to find its challenge.");
  }, 720);
}

// ---------------------------------------------------------------- spawn
world.afterEvents.playerSpawn.subscribe((ev) => {
  const p = ev.player;
  // Clear any camera left over from an older version of this addon (needs Cheats ON to work).
  try { p.runCommand("camera @s clear"); } catch (e) {}
  if (!ev.initialSpawn) {
    if (p.hasTag("in_ritual")) soulWins(p);
    else { CHALLENGE.delete(p.id); }
    return;
  }
  if (!prop("anchor")) prop("anchor", JSON.stringify({ x: Math.floor(p.location.x) + 26, y: Math.floor(p.location.y), z: Math.floor(p.location.z) }));
  if (!p.hasTag("intro_v3")) {
    p.addTag("intro_v3");
    setStage(p, 1);
    playIntro(p);
    buildVillage(p);
    buildShrines(p);
  }
  spawnNpcs(p);
});

// ---------------------------------------------------------------- NPCs (custom player-style entities)
function spawnNpcs(p) {
  const dim = world.getDimension("overworld");
  NPCS.forEach((npc, i) => {
    const tag = `npc_${npc.id}`;
    if (dim.getEntities({ tags: [tag] }).length) return;
    const ang = (i / NPCS.length) * Math.PI * 2;
    try {
      const e = p.dimension.spawnEntity(npc.type, {
        x: p.location.x + Math.cos(ang) * 4, y: p.location.y, z: p.location.z + Math.sin(ang) * 4,
      });
      e.nameTag = npc.name;
      e.addTag(NPC_TAG); e.addTag(tag); e.addTag(`home_${p.id}`);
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
    try { npc.teleport({ x: home.location.x + dx, y: home.location.y, z: home.location.z + dz }, { dimension: dim }); } catch (e) {}
  }
}, 40);

// NPCs answer when their name is in a player's chat message.
world.afterEvents.chatSend.subscribe((ev) => {
  const msg = ev.message.toLowerCase();
  const npc = NPCS.find((n) => msg.includes(n.name.toLowerCase()));
  if (!npc) return;
  system.runTimeout(() => {
    const line = NPC_LINES[Math.floor(Math.random() * NPC_LINES.length)];
    world.sendMessage(`§7<${npc.name}> §f${line}`);
  }, 60);
});

// ---------------------------------------------------------------- village (4 houses, a well)
function buildVillage(p) {
  const a = anchor();
  const dim = p.dimension;
  const cx = a.x - 30, cz = a.z - 30, y = a.y;
  fillBox(dim, cx - 14, y - 1, cz - 14, cx + 14, y - 1, cz + 14, "minecraft:grass_block");
  fillBox(dim, cx - 14, y, cz - 14, cx + 14, y + 6, cz + 14, "minecraft:air");
  fillBox(dim, cx - 1, y - 1, cz - 1, cx + 1, y - 1, cz + 1, "minecraft:dirt_path");
  setBlock(dim, cx, y, cz, "minecraft:stone_bricks");
  setBlock(dim, cx, y + 1, cz, "minecraft:water");
  const houses = [[-9, -9], [5, -9], [-9, 5], [5, 5]];
  for (const [hx, hz] of houses) {
    const x0 = cx + hx, z0 = cz + hz;
    fillBox(dim, x0, y - 1, z0, x0 + 4, y - 1, z0 + 4, "minecraft:cobblestone");
    fillBox(dim, x0, y, z0, x0 + 4, y + 2, z0 + 4, "minecraft:oak_planks");
    fillBox(dim, x0 + 1, y + 1, z0 + 1, x0 + 3, y + 2, z0 + 3, "minecraft:air");
    fillBox(dim, x0 - 1, y + 3, z0 - 1, x0 + 5, y + 3, z0 + 5, "minecraft:dark_oak_planks");
    fillBox(dim, x0 + 1, y + 4, z0 + 1, x0 + 3, y + 4, z0 + 3, "minecraft:dark_oak_planks");
    setBlock(dim, x0 + 2, y, z0, "minecraft:air");
    setBlock(dim, x0 + 2, y + 1, z0, "minecraft:air");
    setBlock(dim, x0 + 2, y + 1, z0 + 4, "minecraft:glass_pane");
  }
}

// ---------------------------------------------------------------- shrines: 1 real + 5 copies
function buildShrine(dim, cx, y, cz, real) {
  fillBox(dim, cx - 3, y - 1, cz - 3, cx + 3, y - 1, cz + 3, "minecraft:stone_bricks");
  fillBox(dim, cx - 3, y, cz - 3, cx + 3, y + 5, cz + 3, "minecraft:air");
  for (const [dx, dz] of [[-3, -3], [3, -3], [-3, 3], [3, 3]])
    fillBox(dim, cx + dx, y, cz + dz, cx + dx, y + 4, cz + dz, "minecraft:chiseled_stone_bricks");
  fillBox(dim, cx - 3, y + 5, cz - 3, cx + 3, y + 5, cz + 3, "minecraft:stone_bricks");
  fillBox(dim, cx - 3, y, cz - 3, cx + 3, y, cz + 3, "minecraft:stone_bricks");
  setBlock(dim, cx, y, cz, real ? "minecraft:soul_soil" : "minecraft:deepslate");
}

function buildShrines(p) {
  const a = anchor();
  const dim = p.dimension;
  const spots = [
    { x: a.x, z: a.z }, { x: a.x + 14, z: a.z }, { x: a.x - 14, z: a.z },
    { x: a.x, z: a.z + 14 }, { x: a.x, z: a.z - 14 }, { x: a.x + 14, z: a.z + 14 },
  ].slice(0, SHRINE_COPIES);
  const pick = Math.floor(Math.random() * spots.length);
  spots.forEach((s, i) => { s.real = i === pick; buildShrine(dim, s.x, a.y, s.z, s.real); });
  const real = spots[pick];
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
    particle(dim, { x: real.x + 0.5, y: real.y + 1.2, z: real.z + 0.5 }, "minecraft:soul_particle");
  }
}, 20);

// ---------------------------------------------------------------- biome challenges
const currentTask = (p) => BIOME_TASKS.find((t) => !p.hasTag(`done_${t.biome}`));

function buildArena(p) {
  const dim = p.dimension;
  const cx = Math.floor(p.location.x) + 8, cy = Math.floor(p.location.y), cz = Math.floor(p.location.z) + 8;
  fillBox(dim, cx - 5, cy - 1, cz - 5, cx + 5, cy - 1, cz + 5, "minecraft:stone_bricks");
  fillBox(dim, cx - 5, cy, cz - 5, cx + 5, cy + 3, cz + 5, "minecraft:air");
  fillBox(dim, cx - 5, cy - 1, cz - 5, cx - 5, cy + 2, cz - 5, "minecraft:mossy_stone_bricks");
  fillBox(dim, cx + 5, cy - 1, cz + 5, cx + 5, cy + 2, cz + 5, "minecraft:mossy_stone_bricks");
  return { cx, cy, cz };
}

function startChallenge(p, task) {
  const arena = buildArena(p);
  const st = { biome: task.biome, kind: task.kind, arena, step: 0 };
  CHALLENGE.set(p.id, st);
  title(p, task.kind === "fight" ? task.boss : "Puzzle", task.hint, 100);
  sound(p, "mob.wither.ambient", 0.8, 0.7);
  music(p, task.kind === "fight" ? "cursed.bgm.battle" : "cursed.bgm.calm");
  if (task.kind === "fight") {
    try {
      const boss = p.dimension.spawnEntity(task.mob, { x: arena.cx + 0.5, y: arena.cy, z: arena.cz + 0.5 });
      boss.nameTag = task.boss;
      boss.addTag("challenge_boss");
      boss.addTag(`boss_of_${p.id}`);
      boss.addEffect("minecraft:strength", 20 * 60 * 5, { amplifier: 1, showParticles: false });
    } catch (e) { console.warn("boss: " + e); }
  } else {
    st.pads = [];
    for (let i = 0; i < task.steps; i++) {
      const ang = (i / task.steps) * Math.PI * 2;
      const pad = { x: arena.cx + Math.round(Math.cos(ang) * 3), z: arena.cz + Math.round(Math.sin(ang) * 3) };
      st.pads.push(pad);
      setBlock(p.dimension, pad.x, arena.cy - 1, pad.z, task.pad);
    }
  }
}

function endChallenge(p, task) {
  CHALLENGE.delete(p.id);
  p.addTag(`done_${task.biome}`);
  give(p, task);
  sound(p, "random.levelup", 0.8, 1);
  title(p, task.name, task.lore, 80);
  p.sendMessage(`§a${task.biome} challenge complete. You got: §e${task.name}`);
  music(p, "");
}

// Checks every 20 ticks: biome detection, challenge start, pad order.
system.runInterval(() => {
  for (const p of world.getAllPlayers()) {
    if (stageOf(p) !== 1) continue;
    const task = currentTask(p);
    if (!task) {
      setStage(p, 7);
      p.sendMessage("§eAll biome challenges done. Find the real shrine within 150 seconds.");
      title(p, "The shrine", "Find the real one", 80);
      sound(p, "random.levelup", 0.6, 0.9);
      SEARCH_STATE.set(p.id, { endTick: system.currentTick + SEARCH_SECONDS * 20, hold: 0 });
      music(p, "cursed.bgm.calm");
      continue;
    }
    const st = CHALLENGE.get(p.id);
    if (st && st.biome === task.biome) {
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
            p.onScreenDisplay.setActionBar("§cWrong pad. Start again from 1.");
          }
        }
      } else if (st.kind === "fight") {
        p.onScreenDisplay.setActionBar(`§cBoss: ${task.boss}`);
      }
      continue;
    }
    // Not started yet: stand in the biome for DISCOVER_SECONDS to start its challenge.
    for (const t of BIOME_TASKS) p.runCommand(`tag @s remove in_${t.biome}`);
    p.runCommand(`execute if biome ~ ~ ~ minecraft:${task.biome} run tag @s add in_${task.biome}`);
    if (p.hasTag(`in_${task.biome}`)) {
      const secs = (DISCOVER.get(p.id) || 0) + 1;
      DISCOVER.set(p.id, secs);
      music(p, "cursed.bgm.calm");
      p.onScreenDisplay.setActionBar(`§6${task.biome}: finding the challenge ${Math.max(0, DISCOVER_SECONDS - secs)}s`);
      if (secs >= DISCOVER_SECONDS) {
        DISCOVER.delete(p.id);
        startChallenge(p, task);
      }
    } else {
      DISCOVER.delete(p.id);
    }
  }
}, 20);

world.afterEvents.entityDie.subscribe((ev) => {
  const dead = ev.deadEntity;
  if (!dead) return;
  if (dead.hasTag("challenge_boss")) {
    const ownerTag = dead.getTags().find((t) => t.startsWith("boss_of_"));
    const owner = ownerTag && world.getAllPlayers().find((pl) => pl.id === ownerTag.slice(8));
    const task = owner && BIOME_TASKS.find((t) => t.kind === "fight" && CHALLENGE.get(owner.id)?.biome === t.biome);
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

// ---------------------------------------------------------------- search for the real shrine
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
      p.onScreenDisplay.setActionBar(`§bReal altar. Hold ${Math.max(0, SEARCH_HOLD - s.hold)}s`);
      if (s.hold >= SEARCH_HOLD) { SEARCH_STATE.delete(p.id); startRitual(p); continue; }
    } else {
      s.hold = 0;
      p.onScreenDisplay.setActionBar(`§cFind the real shrine: ${left}s`);
    }
    if (system.currentTick >= s.endTick) {
      p.sendMessage("§cTime is up. The shrines have changed. Search again.");
      sound(p, "random.anvil_land", 0.5, 0.5);
      buildShrines(p);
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
  try {
    const soul = p.dimension.spawnEntity("minecraft:husk", { x: real.x + 0.5, y: real.y + 1, z: real.z + 0.5 });
    soul.nameTag = "§4Cursed Soul";
    soul.addTag("cursed_soul");
    soul.addTag(`soul_of_${p.id}`);
    soul.addEffect("minecraft:resistance", 20 * 60 * 10, { amplifier: 1, showParticles: false });
    soul.addEffect("minecraft:strength", 20 * 60 * 10, { amplifier: 1, showParticles: false });
  } catch (e) { console.warn("soul: " + e); }
  RITUAL.set(p.id, { phase: 1, tick: 0 });
  p.sendMessage("§cThe fight begins. At half health the soul calls two Echoes.");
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
      const ang = r.tick * 0.2 + (i / n) * Math.PI * 2;
      particle(s.dimension, { x: s.location.x + Math.cos(ang) * 1.6, y: s.location.y + 1, z: s.location.z + Math.sin(ang) * 1.6 }, "minecraft:soul_particle");
    }
    const hp = s.getComponent("minecraft:health");
    if (hp && r.phase === 1 && hp.currentValue <= hp.defaultValue / 2) {
      r.phase = 2;
      p.sendMessage("§dPhase 2: the Echoes appear.");
      sound(p, "mob.wither.ambient", 0.8, 0.5);
      for (let k = 0; k < 2; k++) {
        try {
          const e = s.dimension.spawnEntity("minecraft:zombie", { x: s.location.x + (k ? 2 : -2), y: s.location.y, z: s.location.z });
          e.nameTag = "§7Echo";
          e.addTag("echo");
          e.addTag(`echo_of_${p.id}`);
        } catch (e) {}
      }
    }
    if (hp && r.phase === 2 && hp.currentValue <= hp.defaultValue * 0.2) {
      r.phase = 3;
      p.sendMessage("§4Phase 3: the soul uses its last strength.");
      sound(p, "mob.wither.shoot", 0.9, 0.6);
    }
  }
}, 4);

// ---------------------------------------------------------------- endings
function despawnNpcs() {
  const dim = world.getDimension("overworld");
  for (const e of dim.getEntities({ tags: [NPC_TAG] })) {
    particle(dim, e.location, "minecraft:explosion_emitter");
    e.remove();
  }
}

function playerWins(p) {
  p.removeTag("in_ritual");
  RITUAL.delete(p.id);
  setStage(p, 9);
  sound(p, "random.totem", 0.8, 1);
  despawnNpcs();
  for (let i = 0; i < 20; i++) {
    system.runTimeout(() => {
      if (!p.isValid()) return;
      const ang = (i / 20) * Math.PI * 2;
      particle(p.dimension, { x: p.location.x + Math.cos(ang) * 3, y: p.location.y + 1.5, z: p.location.z + Math.sin(ang) * 3 }, "minecraft:totem_particle");
    }, i * 2);
  }
  system.runTimeout(() => {
    if (!p.isValid()) return;
    music(p, "");
    title(p, "Chapter 2", "...a small hand, still warm...", 140);
    p.sendMessage("§dYou won. The real story starts now.");
  }, 60);
}

function soulWins(p) {
  p.removeTag("in_ritual");
  RITUAL.delete(p.id);
  setStage(p, 9);
  const real = JSON.parse(prop("realAltar"));
  try {
    const child = p.dimension.spawnEntity("minecraft:zombie", { x: real.x + 0.5, y: real.y + 1, z: real.z + 0.5 });
    child.nameTag = "§5The Child";
    child.addTag("monster_child");
  } catch (e) {}
  sound(p, "mob.wither.death", 0.8, 0.5);
  despawnNpcs();
  system.runTimeout(() => {
    if (!p.isValid()) return;
    music(p, "");
    title(p, "Chapter 2", "...the child looks up at you...", 140);
    p.sendMessage("§4The soul won. It gave birth to a monster.");
  }, 60);
}
