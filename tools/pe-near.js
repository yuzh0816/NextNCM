// Print the strings referenced by RIP-relative LEA/MOV instructions around a
// given RVA of a PE image. Usage: node tools/pe-near.js <dll> <rva> [bytes]
const fs = require('fs');

const file = process.argv[2];
const target = parseInt(process.argv[3], 0);
const window = parseInt(process.argv[4] || '256', 0);
const buf = fs.readFileSync(file);

const peOff = buf.readUInt32LE(0x3c);
const sections = buf.readUInt16LE(peOff + 6);
const optSize = buf.readUInt16LE(peOff + 20);
const secTable = peOff + 24 + optSize;
const imageBase = Number(buf.readBigUInt64LE(peOff + 24 + 24));
const secs = [];
for (let i = 0; i < sections; i++) {
  const off = secTable + i * 40;
  secs.push({
    name: buf.toString('ascii', off, off + 8).replace(/\0+$/, ''),
    vsize: buf.readUInt32LE(off + 8),
    va: buf.readUInt32LE(off + 12),
    rawSize: buf.readUInt32LE(off + 16),
    raw: buf.readUInt32LE(off + 20),
  });
}

function toOff(rva) {
  for (const s of secs) {
    const size = Math.max(s.vsize, s.rawSize);
    if (rva >= s.va && rva < s.va + size) return s.raw + (rva - s.va);
  }
  return -1;
}

function cstring(rva, max = 300) {
  const off = toOff(rva);
  if (off < 0) return null;
  let end = off;
  while (end < buf.length && end - off < max && buf[end] >= 0x20 && buf[end] < 0x7f) end++;
  if (end - off < 4) return null;
  return buf.toString('latin1', off, end);
}

const start = Math.max(0, target - window);
const end = Math.min(buf.length, target + 64);
console.log(`imageBase=0x${imageBase.toString(16)} target=0x${target.toString(16)}`);
const startOff = toOff(start);
const endOff = toOff(end);
for (let i = startOff; i >= 0 && i < endOff - 7; i++) {
  // 48/4c 8d <modrm> disp32  (lea reg,[rip+disp])
  if ((buf[i] === 0x48 || buf[i] === 0x4c) && buf[i + 1] === 0x8d) {
    const modrm = buf[i + 2];
    if ((modrm & 0xc7) === 0x05) {
      const disp = buf.readInt32LE(i + 3);
      const insnRva = start + (i - startOff);
      const targetRva = insnRva + 7 + disp;
      const text = cstring(targetRva);
      if (text) {
        console.log(`  0x${insnRva.toString(16)}: lea -> 0x${targetRva.toString(16)}  "${text}"`);
      }
    }
  }
}
