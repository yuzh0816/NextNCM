// Locate RIP-relative string references around a crash address inside a PE.
// Usage: node tools/pe-window.js <dll> <rva-hex> [bytes-before] [bytes-after]
const fs = require('fs');

const [, , file, rvaArg, beforeArg, afterArg] = process.argv;
const rva = parseInt(rvaArg, 16);
const before = parseInt(beforeArg || '400', 10);
const after = parseInt(afterArg || '64', 10);
const buf = fs.readFileSync(file);

// --- minimal PE parsing ---------------------------------------------------
const peOff = buf.readUInt32LE(0x3c);
if (buf.readUInt32LE(peOff) !== 0x00004550) throw new Error('not a PE');
const numSections = buf.readUInt16LE(peOff + 6);
const optSize = buf.readUInt16LE(peOff + 20);
const optOff = peOff + 24;
const imageBase = Number(buf.readBigUInt64LE(optOff + 24));
const sizeOfImage = buf.readUInt32LE(optOff + 56);
const sections = [];
const secOff = optOff + optSize;
for (let i = 0; i < numSections; i++) {
  const off = secOff + i * 40;
  const name = buf.toString('ascii', off, off + 8).replace(/\0+$/, '');
  sections.push({
    name,
    vsize: buf.readUInt32LE(off + 8),
    va: buf.readUInt32LE(off + 12),
    rawSize: buf.readUInt32LE(off + 16),
    rawPtr: buf.readUInt32LE(off + 20),
  });
}
function rvaToOff(r) {
  for (const s of sections) {
    if (r >= s.va && r < s.va + Math.max(s.vsize, s.rawSize)) {
      return s.rawPtr + (r - s.va);
    }
  }
  return -1;
}
function offToRva(o) {
  for (const s of sections) {
    if (o >= s.rawPtr && o < s.rawPtr + s.rawSize) return s.va + (o - s.rawPtr);
  }
  return -1;
}
function readCString(r) {
  const o = rvaToOff(r);
  if (o < 0 || o >= buf.length) return null;
  let end = o;
  while (end < buf.length && end < o + 300 && buf[end] >= 0x20 && buf[end] < 0x7f) end++;
  if (end - o < 4) return null;
  return buf.toString('ascii', o, end);
}

console.log(`imageBase=0x${imageBase.toString(16)} sizeOfImage=0x${sizeOfImage.toString(16)}`);
console.log('sections: ' + sections.map((s) => `${s.name}@0x${s.va.toString(16)}+0x${s.vsize.toString(16)}`).join(', '));

const crashOff = rvaToOff(rva);
console.log(`rva 0x${rva.toString(16)} -> file offset 0x${crashOff.toString(16)}`);
const start = Math.max(0, crashOff - before);
const end = Math.min(buf.length, crashOff + after);

// Disassemble-ish: walk bytes and decode the few patterns that carry a
// RIP-relative displacement, then report printable targets.
const leaPatterns = [
  [0x48, 0x8d, 0x0d], // lea rcx,[rip+d]
  [0x48, 0x8d, 0x15], // lea rdx,[rip+d]
  [0x48, 0x8d, 0x05], // lea rax,[rip+d]
  [0x48, 0x8d, 0x1d], // lea rbx,[rip+d]
  [0x4c, 0x8d, 0x05], // lea r8,[rip+d]
  [0x4c, 0x8d, 0x0d], // lea r9,[rip+d]
  [0x4c, 0x8d, 0x15], // lea r10,[rip+d]
];
const hits = [];
for (let i = start; i + 7 < end; i++) {
  for (const p of leaPatterns) {
    if (buf[i] === p[0] && buf[i + 1] === p[1] && buf[i + 2] === p[2]) {
      const disp = buf.readInt32LE(i + 3);
      const nextRva = offToRva(i) + 7;
      if (nextRva < 0) continue;
      const target = nextRva + disp;
      const s = readCString(target);
      if (s) hits.push({ at: i - crashOff, target, s });
    }
  }
}
const seen = new Set();
for (const h of hits) {
  if (seen.has(h.s)) continue;
  seen.add(h.s);
  console.log(`  [${h.at > 0 ? '+' : ''}${h.at}] -> 0x${h.target.toString(16)}  "${h.s}"`);
}

// Also dump raw hex around the breakpoint for manual inspection.
const from = Math.max(0, crashOff - 48);
const hex = [];
for (let i = from; i < Math.min(buf.length, crashOff + 16); i++) hex.push(buf[i].toString(16).padStart(2, '0'));
console.log('bytes: ' + hex.join(' '));
