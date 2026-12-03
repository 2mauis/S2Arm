#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 S2Arm contributors
"""金手指面板（Cheats.java）逐个对参照，参照都不是被测的 Java：
- 切段：服务层 services/S2A.Services/Cheats.cs 的 Entry / Parse 原文取出来编成 C# 小程序，按服务层读法（File.ReadAllText）读同一批 txt，
  条目名与主代码标记逐个对（开关键「文件名/条目名」要和服务层认的一样，开了才真生效）；
- 列哪些文件、版本对不对得上：启动器 pack/jobs/cheats.py listing() 本身（Mac #2489 定的口径：公开库来源且版本不符不列，全等），
  在一批构造的金手指目录上逐个对（换掉的只有「本局构建号」与「目录在哪」两处取数）。
负对照：去掉公开库不列、构建号不统一大写、不认首行 BID=、BID= 两边只认 ASCII 空白、切行用 Java strip、没有指令的段也算、不去 BOM，
各自要红在想证的那一项（列出对不上的那一项），别处崩了不算。
"""
from pathlib import Path
import os
import random
import shutil
import subprocess
import sys
import tempfile
import unittest

ANDROID = Path(__file__).resolve().parents[1]
REPO = ANDROID.parent
JAVA = ANDROID / 'app/src/main/java/org/s2arm/android'
CHEATS_CS = REPO / 'services/S2A.Services/Cheats.cs'
JOBS = REPO / 'pack/jobs'

JAVA_PROBE = r'''package org.s2arm.android;
import java.nio.file.*; import java.util.*;
public final class CheatsProbe {
    public static void main(String[] a) throws Exception {
        StringBuilder out = new StringBuilder();
        if (a[0].equals("parse")) {
            for (String p : Files.readAllLines(Path.of(a[1]))) {
                out.append("== ").append(Path.of(p).getFileName()).append('\n');
                List<Cheats.Section> r;
                try { r = Cheats.parse(Cheats.text(Files.readAllBytes(Path.of(p)))); }
                catch (RuntimeException e) { out.append("<crash ").append(e.getClass().getSimpleName()).append(">\n"); continue; }
                if (r == null) { out.append("null\n"); continue; }
                for (Cheats.Section s : r) out.append(s.name).append('\t').append(s.master ? 1 : 0).append('\n');
            }
        } else {
            for (String line : Files.readAllLines(Path.of(a[1]))) {
                String[] f = line.split("\t", -1);   // 目录<TAB>本局构建号
                out.append("== ").append(Path.of(f[0]).getFileName()).append('\n');
                for (Cheats.File c : Cheats.load(Path.of(f[0]), Cheats.gameBuild(f[1])))
                    if (!c.names.isEmpty()) out.append(c.name).append('\t').append(c.versionOk ? 1 : 0).append('\n');
            }
        }
        System.out.print(out);
    }
}
'''

CS_PROGRAM = r'''using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
internal static class Cheats
{
%s
%s
}
internal static class Program
{
    private static void Main(string[] args)
    {
        var o = new StringBuilder();
        foreach (string p in File.ReadAllLines(args[0]))
        {
            o.Append("== ").Append(Path.GetFileName(p)).Append('\n');
            var r = Cheats.Parse(Path.GetFileName(p), File.ReadAllText(p));
            if (r == null) { o.Append("null\n"); continue; }
            foreach (var e in r) o.Append(e.Name).Append('\t').Append(e.Master ? 1 : 0).Append('\n');
        }
        Console.Out.Write(o.ToString());
    }
}
'''

CSPROJ = '''<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net10.0</TargetFramework>
    <InvariantGlobalization>true</InvariantGlobalization>
    <Nullable>disable</Nullable>
  </PropertyGroup>
</Project>
'''


def block(source, start):
    """从 start 那一行起，到花括号配平为止的原文（Cheats.cs 里的 Entry / Parse）；字符串、字符、注释里的括号不算。"""
    i = source.index(start)
    k = source.index('{', i)
    depth = 0
    while k < len(source):
        c = source[k]
        if source.startswith('//', k):
            k = source.index('\n', k)
            continue
        if c in '"\'':
            k += 1
            while source[k] != c:
                k += 2 if source[k] == '\\' else 1
        elif c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                return source[i:k + 1]
        k += 1
    raise AssertionError('unbalanced ' + start)


SPACES = [' ', ' ', '　', '​', '\u0085', ' ', '\x0b', '\x0c', '﻿']


def parse_corpus(root):
    """一批 txt：iOS 单测的写法、各种空白、括号、BOM、CRLF、随机拼的段（固定种子）。"""
    texts = {
        'ios_lf': "[Game US 1.0.5]\n\n[Money Max]\n580F0000 04824468\n580F1000 00000370\n\n{Master}\n04000000 00000010 00000001\n[Job Points]\n780F0000 00000088\n",
        'outside': "04000000 00000010 00000001\n[a]\n1\n",
        'empty_names': "[]\n1\n{}\n2\n[ \t]\n3\n",
        'bad_open': "[坏\n04000000 00000010 00000001\n",
        'bad_pair': "[a}\n1\n",
        'bad_later': "[a]\n1\n[b\n",
        'title_only': "[只有标题]\n\n",
        'folders': "[Character]\n20000000\n[Inf HP]\n04000000 00000010 00000001\n[Damage end]\n20000001\n{m}\n20000000\n",
        'bom': "﻿[Money]\n04000000 00000010 00000001\n",
        'bom_twice': "﻿﻿[Money]\n1\n",
        'cr_only': "[a]\r1\r[b]\r2\r",
        'unicode_name': "[无限血量 ♥]\n1\n[日本語]\n2\n",
        'brackets_inside': "[a [b] c]\n1\n{x}y}\n2\n",
        'lone': "[\n1\n",
        'single_char': "[\n",
    }
    for i, sp in enumerate(SPACES):
        texts['space%02d' % i] = f"{sp}[ {sp}name{sp} ]{sp}\n{sp}04000000 00000010 00000001{sp}\n"
    rng = random.Random(528)
    parts = ['[a]', '[b c]', '{m}', '[]', '{}', '04000000 00000010 00000001', '20000000', '20000001', '', ' ', '\t', '[x', 'x]', ' [n] ', '　']
    for i in range(120):
        texts['random%03d' % i] = rng.choice(['\n', '\r\n']).join(rng.choice(parts) for _ in range(rng.randint(0, 9)))
    paths = []
    for name, text in sorted(texts.items()):
        p = root / (name + '.txt')
        p.write_bytes(text.encode('utf-8'))
        paths.append(p)
    return paths


BID_GAME = '0123456789ABCDEF'
BODY = "[x]\n04000000 00000010 00000001\n[y]\n04000000 00000020 00000002\n"


def listing_corpus(root):
    """一批金手指目录：文件名（16 位十六进制大小写、带库简名、玩家起的名）× 首行（BID= 各种写法）× 来源 × 本局构建号（相符 / 不符 / 小写 / 不知道）。"""
    heads = ['', '[cheatsdb BID=0123456789ABCDEF]', '[cheatsdb BID=FEDCBA9876543210aa]', 'BID = 0123456789abcdef', 'BID = FEDCBA9876543210',
             'bid=FEDCBA9876543210', 'BID=0123456789ABCDE', 'xxBIDBID=0123456789ABCDEF yy', 'BID=　0123456789ABCDEF']
    names = ['0123456789ABCDEF.txt', '0123456789abcdef.cheatsdb.txt', 'FEDCBA9876543210.txt', 'FEDCBA9876543210.gfx.txt', 'my cheats.txt', '0123456789ABCDE.txt']
    froms = [None, 'library', 'player']
    games = [BID_GAME + '00112233', BID_GAME.lower() + 'ff', 'FEDCBA9876543210', '', '0123']
    rng = random.Random(2489)
    lines = []
    for d in range(60):
        dd = root / ('dir%02d' % d)
        dd.mkdir()
        sources = {}
        for n in rng.sample(names, rng.randint(1, len(names))):
            head = rng.choice(heads)
            (dd / n).write_text((head + '\n' if head else '') + BODY, encoding='utf-8')
            f = rng.choice(froms)
            if f:
                sources[n] = {'from': f, 'repo': 'r', 'path': n, 'author': '', 'license': ''}
        if sources:
            import json
            (dd / 'sources.json').write_text(json.dumps(sources, ensure_ascii=False), encoding='utf-8')
        lines.append(f'{dd}\t{rng.choice(games)}')
    return lines


def python_listing(lines):
    """启动器 listing() 本身：本局构建号、目录在哪两处取数换掉，其余原样跑。输出同 Java 探针（有条目的文件、ok）。"""
    sys.path.insert(0, str(JOBS))   # listing() 里还要现取 layout：整段都留着
    try:
        return _python_listing(lines)
    finally:
        sys.path.remove(str(JOBS))


def _python_listing(lines):
    import cheats
    out = []
    for line in lines:
        d, game = line.split('\t')
        bid = game[:16].upper() if len(game) >= 16 else ''   # 同 cheats.main_build：主程序构建号前 16 位、大写；没有 = ''
        saved = cheats.main_build, cheats.cheats_dir
        cheats.main_build = lambda c, g, bid=bid: bid
        cheats.cheats_dir = lambda c, gid, create=True, d=d: Path(d)
        try:
            items = cheats.listing(None, {'id': '0100000000010000'})['items']
        finally:
            cheats.main_build, cheats.cheats_dir = saved
        out.append('== ' + Path(d).name)
        seen = {}
        for it in items:
            seen.setdefault(it['file'], 1 if it['ok'] else 0)
        out += ['%s\t%d' % (f, ok) for f, ok in sorted(seen.items())]
    return out


class CheatsReferenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix='s2a-cheats-ref-'))
        corpus = cls.tmp / 'parse'
        corpus.mkdir()
        cls.parse_list = cls.tmp / 'parse.list'
        cls.parse_list.write_text('\n'.join(str(p) for p in parse_corpus(corpus)) + '\n', encoding='utf-8')
        listing = cls.tmp / 'listing'
        listing.mkdir()
        cls.listing_lines = listing_corpus(listing)
        cls.listing_list = cls.tmp / 'listing.list'
        cls.listing_list.write_text('\n'.join(cls.listing_lines) + '\n', encoding='utf-8')
        cls.csharp = cls.run_csharp()
        cls.python = python_listing(cls.listing_lines)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    @classmethod
    def run_csharp(cls):
        dotnet = os.environ.get('DOTNET') or shutil.which('dotnet')
        if not dotnet:
            raise AssertionError('dotnet not found: the reference is the services Cheats.Parse itself')
        src = CHEATS_CS.read_text(encoding='utf-8')
        proj = cls.tmp / 'cs'
        proj.mkdir()
        (proj / 'Program.cs').write_text(CS_PROGRAM % (block(src, 'public struct Entry'), block(src, 'public static List<Entry> Parse(')), encoding='utf-8')
        (proj / 'Probe.csproj').write_text(CSPROJ, encoding='utf-8')
        (proj / 'nuget.config').write_text('<configuration><packageSources><clear /></packageSources></configuration>\n', encoding='utf-8')
        env = dict(os.environ, DOTNET_CLI_TELEMETRY_OPTOUT='1', DOTNET_NOLOGO='1', DOTNET_CLI_WORKLOAD_UPDATE_NOTIFY_DISABLE='1')
        subprocess.run([dotnet, 'build', str(proj / 'Probe.csproj'), '--configfile', str(proj / 'nuget.config'), '--disable-build-servers',
                        '-p:NuGetAudit=false', '--artifacts-path', str(proj / 'art'), '--verbosity', 'quiet'], check=True, env=env)
        run = subprocess.run([dotnet, str(proj / 'art/bin/Probe/debug/Probe.dll'), str(cls.parse_list)], check=True, capture_output=True, env=env)
        return run.stdout.decode('utf-8').splitlines()

    def java(self, source, *args):
        with tempfile.TemporaryDirectory() as t:
            tmp = Path(t)
            pkg = tmp / 'src/org/s2arm/android'
            pkg.mkdir(parents=True)
            (pkg / 'Cheats.java').write_text(source, encoding='utf-8')
            shutil.copy(JAVA / 'Json.java', pkg / 'Json.java')
            (pkg / 'CheatsProbe.java').write_text(JAVA_PROBE, encoding='utf-8')
            subprocess.run(['javac', '-encoding', 'UTF-8', '-d', str(tmp / 'out')] + [str(p) for p in pkg.glob('*.java')], check=True)
            run = subprocess.run(['java', '-Dfile.encoding=UTF-8', '-Dstdout.encoding=UTF-8', '-cp', str(tmp / 'out'), 'org.s2arm.android.CheatsProbe'] + [str(a) for a in args],
                                 capture_output=True)
            if run.returncode != 0:
                return ['<probe exited %d>' % run.returncode]
            return run.stdout.decode('utf-8').splitlines()

    @staticmethod
    def diff(java, ref, label):
        """按「== 名字」分块逐块比，回对不上的块（块名: Java … / 参照 …）。"""
        def blocks(lines):
            out, cur = {}, None
            for l in lines:
                if l.startswith('== '):
                    cur = l[3:]
                    out[cur] = []
                elif cur is not None:
                    out[cur].append(l)
            return out
        j, r = blocks(java), blocks(ref)
        if not j:
            return ['%s probe: %s' % (label, java[:1])]
        return ['%s: Java %s, %s %s' % (k, j.get(k), label, r.get(k)) for k in sorted(set(j) | set(r)) if j.get(k) != r.get(k)]

    def parse_mismatches(self, source):
        return self.diff(self.java(source, 'parse', self.parse_list), self.csharp, 'Cheats.Parse')

    def listing_mismatches(self, source):
        """逐个文件比：「目录/文件: Java 1|0|absent, listing() 1|0|absent」（1 = 列且版本相符，0 = 列但标不符，absent = 不列）。"""
        java = self.java(source, 'listing', self.listing_list)
        def files(lines):
            out, cur = {}, None
            for l in lines:
                if l.startswith('== '):
                    cur = l[3:]
                elif cur is not None and '\t' in l:
                    name, ok = l.split('\t')
                    out[cur + '/' + name] = ok
            return out
        j, r = files(java), files(self.python)
        if not j:
            return ['listing probe: %s' % java[:1]]
        return ['%s: Java %s, listing() %s' % (k, j.get(k, 'absent'), r.get(k, 'absent')) for k in sorted(set(j) | set(r)) if j.get(k) != r.get(k)]

    def first_line(self, mismatch):
        """对不上的那一项（目录/文件）的首行。"""
        rel = mismatch.split(':')[0]
        return (self.tmp / 'listing' / rel).read_text(encoding='utf-8').split('\n', 1)[0]

    def test_parse_matches_services(self):
        self.assertEqual(self.parse_mismatches(JAVA.joinpath('Cheats.java').read_text(encoding='utf-8')), [])
        print('Cheats.parse = Cheats.cs Parse: %d files' % sum(1 for l in self.csharp if l.startswith('== ')))

    def test_listing_matches_launcher(self):
        self.assertEqual(self.listing_mismatches(JAVA.joinpath('Cheats.java').read_text(encoding='utf-8')), [])
        listed = sum(1 for l in self.python if not l.startswith('== '))
        hidden = sum(1 for l in self.python if l.endswith('\t0'))
        print('Cheats.load = launcher listing(): %d directories, %d files listed (%d marked mismatching)' % (len(self.listing_lines), listed, hidden))

    def test_negative_controls(self):
        source = JAVA.joinpath('Cheats.java').read_text(encoding='utf-8')
        print('【负对照开始】', flush=True)   # 变异按设计对不上的输出不进门禁红步摘要（tools/test_wired_lint.py 负对照标记）
        self.addCleanup(lambda: print('【负对照结束】', flush=True))
        for check, old, new, want in [
            # 公开库来源、版本不符也列（Mac #2489 前的面板）：Java 列了、启动器不列
            (self.listing_mismatches, '        if (!ok && "library".equals(from)) return null;\n', '',
             lambda m: m.endswith(': Java 0, listing() absent')),
            # 本局构建号不统一大写：小写的本局构建号把相符的判成不符
            (self.listing_mismatches, 'buildId.substring(0, 16).toUpperCase(Locale.ROOT)', 'buildId.substring(0, 16)',
             lambda m: m.endswith(': Java 0, listing() 1')),
            # 不认首行 BID=：15 位文件名（文件名不算构建号）首行写着别的版本，启动器判不符、Java 当不知道
            (self.listing_mismatches, '        if (bid != null) return bid;\n', '',
             lambda m: '/0123456789ABCDE.txt: Java 1, listing() 0' in m),
            # BID= 两边只认 ASCII 空白：首行用不换行 / 全角空格的那几份对不上
            (self.listing_mismatches, 'return Character.isWhitespace(c) || Character.isSpaceChar(c) || c == 0x85;', 'return c == 32 || c == 9;',
             lambda m: any(sp in self.first_line(m) for sp in ('\u00a0', '\u3000'))),
            # 切行用 Java strip（不认不换行空格；SPACES[0] 是不换行空格）
            (self.parse_mismatches, '            String l = trim(raw);', '            String l = raw.strip();',
             lambda m: m.startswith("space00.txt: Java ['未命名")),
            # 没有指令的段也算
            (self.parse_mismatches, '        if (lines <= 0) return;\n', '',
             lambda m: m.startswith('title_only.txt: Java [') and 'Cheats.Parse []' in m),
            # 不去 BOM（服务层 File.ReadAllText 去）：第一段名字丢了
            (self.parse_mismatches, '        return t.startsWith("\\uFEFF") ? t.substring(1) : t;', '        return t;',
             lambda m: m.startswith("bom.txt: Java ['未命名") and "'Money" in m),
        ]:
            with self.subTest(mutant=new or old.strip()):
                self.assertEqual(source.count(old), 1, old)
                bad = check(source.replace(old, new))
                hit = [b for b in bad if want(b)]
                self.assertTrue(hit, '%s: not red at the intended item; mismatches: %s' % (new or old.strip(), bad[:3]))
                print('  %s → %s' % ((new or old).strip()[:60], hit[0][:180]), flush=True)


if __name__ == '__main__':
    unittest.main()
