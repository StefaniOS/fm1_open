#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// macOS/Linux equivalent of `tools/Build-Web.ps1 -LocalPreview`.
// Compiles the app + browser engine to WebAssembly and writes build/preview/index.html.
// Usage: node tools/build-web-mac.mjs   (set FM1_WASI_SDK to override the compiler location)
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import { dirname, join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const wasi = process.env.FM1_WASI_SDK || join(root, 'build/tools/wasi-sdk-27.0-arm64-macos');
const clang = join(wasi, 'bin/clang');
if (!existsSync(clang)) {
  console.error(`WASI SDK not found at ${wasi}. Download wasi-sdk-27 for macOS and set FM1_WASI_SDK.`);
  process.exit(1);
}
const walk = dir => readdirSync(dir).flatMap(name => {
  const path = join(dir, name);
  return statSync(path).isDirectory() ? walk(path) : [path];
});
const sources = ['app', 'web', 'third_party/synth']
  .flatMap(dir => walk(join(root, dir)))
  .map(path => relative(root, path).split('\\').join('/'))
  .filter(name => name.endsWith('.c') && !name.startsWith('app/board/'))
  .sort();

const out = join(root, 'build/web');
mkdirSync(out, { recursive: true });
const wasm = join(out, 'simulator.wasm');
const args = [
  `--sysroot=${join(wasi, 'share/wasi-sysroot')}`,
  '-std=c11', '-O2', '-fwrapv', '-fno-fast-math', '-ffp-contract=off',
  '-DFM1_HOST_TEST', '-DFM1_OPEN_WEB', '-Wall', '-Wextra', '-Werror',
  '-Wno-unused-function', '-Wno-array-parameter', '-mexec-model=reactor',
  ...['web/engine', 'web/synth', 'third_party/synth', 'sdk/include', 'app/synth', 'app'].map(d => '-I' + join(root, d)),
  ...sources.map(s => join(root, s)),
  '-Wl,--strip-all', '-Wl,-z,stack-size=131072', '-Wl,--initial-memory=4194304', '-Wl,--max-memory=33554432',
  '-o', wasm,
];
console.log(`Compiling ${sources.length} C files to WebAssembly`);
execFileSync(clang, args, { stdio: 'inherit' });

const sha = buf => createHash('sha256').update(buf).digest('hex');
const version = /^#define FM1_RELEASE_VERSION "(V\d+)"/m.exec(readFileSync(join(root, 'app/version.h'), 'utf8'));
if (!version) throw new Error('Set FM1_RELEASE_VERSION in app/version.h.');
const bytes = readFileSync(wasm);
const simulation = JSON.stringify({
  schema: 1, release_version: version[1], sha256: sha(bytes),
  source_sha256: sha(sources.map(s => s + ':' + sha(readFileSync(join(root, s)))).join('\n')),
  sample_bank: 'synthesized-demo', data: bytes.toString('base64'),
});
const html = s => s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;').replace(/'/g, '&#39;');
let page = readFileSync(join(root, 'sdk/Update.html.in'), 'utf8')
  .replace(/<a\b[^>]*href="\/\*FM1_SOURCE_URL\*\/"[^>]*>(.*?)<\/a>/g, '<span>$1 (local preview)</span>');
const notices = ['APP: GPLv3 with the FM1 SDK linking exception; no warranty. Local preview build.'];
for (const file of ['THIRD_PARTY.md', 'LICENSE.md'])
  notices.push(`\n===== ${file} =====\n` + readFileSync(join(root, file), 'utf8'));
const replacements = {
  '/*FM1_SOURCE_URL*/': '',
  '/*FM1_PAYLOAD*/': 'const FM1_PACKAGE = null;',
  '/*FM1_SIMULATOR*/': 'const FM1_SIMULATOR = ' + simulation + ';',
  '/*FM1_I18N*/': readFileSync(join(root, 'sdk/I18n.js'), 'utf8'),
  '/*FM1_SCRIPT*/': readFileSync(join(root, 'sdk/WebUpdate.js'), 'utf8'),
  '/*FM1_SIM_SCRIPT*/': readFileSync(join(root, 'sdk/Simulator.js'), 'utf8'),
  '/*FM1_SAMPLE_SCRIPT*/': readFileSync(join(root, 'sdk/Samples.js'), 'utf8'),
  '/*FM1_NOTICES*/': html(notices.join('\n')),
};
for (const [key, value] of Object.entries(replacements)) page = page.split(key).join(value);
if (/\/\*FM1_[A-Z_]+\*\//.test(page)) throw new Error('Unexpanded HTML placeholder.');
const target = join(root, 'build/preview/index.html');
mkdirSync(dirname(target), { recursive: true });
writeFileSync(target, page);
console.log(`Preview: ${relative(root, target)} (${(bytes.length / 1024).toFixed(0)} KiB wasm)`);
