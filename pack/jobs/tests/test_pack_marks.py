# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 S2Arm contributors
"""刚出完包，立刻推手机 / 起局核记号，不判「逐款表变了」（出包时记的 tablesId 与更新时比的是同一份：都带程序号）。
真跑 ipa._swap_pack 写 iPhone 记录 → rr.pending_ios 读；真跑 build.rewrite_marks 写 Mac 清单 → rr.refresh_mac 读。
S 级优化按关断言（key 为空，只看改写器指纹与逐款表）：S 级开着时 sgradeKey 出包不记，首推仍会判变，另案。
期望手写：有指纹规则（runtime/fix/match/<程序号>.tsv）的款、没有规则的款，两处都不判变；规则改了之后要判变（反过来证明记号不是恒相同）。
撤 ipa.py 传程序号 → iPhone 那条红；撤 build.py 传程序号 → Mac 那条红。"""
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

import jobcase

import build
import host_update
import ipa
import layout
import rewrite_refresh as rr

GID, BID = "0100FE701475A000", "24e483af4f3bed10"


class PackMarks(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp()); self.addCleanup(shutil.rmtree, self.root, ignore_errors=True)
        self.eng = self.root / "engine"
        for d in ("runtime/fix/match", "runtime/fps", "pack/orch"):
            (self.eng / d).mkdir(parents=True)
        shutil.copy(jobcase.ROOT / "pack/orch/dirrename.py", self.eng / "pack/orch/dirrename.py")
        self.c = jobcase.fake_context(self.root, private=self.root, emit=lambda *a, **k: None, library=self.root / "library", work_root=self.root / "work", engine=self.eng, env=lambda: {}, catalog=lambda: {"games": [{"id": GID}]})
        self.info = {}
        self.image, self.pack = self.root / "game/image/ios", self.root / "game/build/ios"
        self.image.mkdir(parents=True); self.pack.mkdir(parents=True)
        sys.path.append(str(jobcase.ROOT))
        for s in (mock.patch.object(layout, "image_ios", return_value=self.image), mock.patch.object(layout, "root_of", return_value=self.root / "game"), mock.patch.object(layout, "hide"),
                  mock.patch.object(layout, "update_info", side_effect=lambda c, g, **f: self.info.setdefault(g, {}).update(f)),
                  mock.patch.object(layout, "game_info", side_effect=lambda c, g: self.info.get(g, {})),
                  mock.patch.object(host_update, "engine_compat", return_value={}), mock.patch.object(host_update, "built_by", return_value="t"),
                  mock.patch.object(ipa, "current_shell_id", return_value="s"), mock.patch.object(rr, "game_bid", return_value=BID),
                  mock.patch.object(rr, "rewriter_id", return_value="rid"), mock.patch.object(rr, "sgrade_off", return_value=True)):
            s.start(); self.addCleanup(s.stop)

    def rules(self, body):
        f = self.eng / "runtime/fix/match" / (GID + ".tsv")
        f.write_text(body) if body else f.unlink(missing_ok=True)

    def test_iphone_fresh_pack_not_pending(self):
        for body in ("", "group g\n"):
            with self.subTest(rules=bool(body)):
                self.rules(body); self.info.clear(); shutil.rmtree(self.image); self.image.mkdir(); self.pack.mkdir(exist_ok=True)
                ipa._swap_pack(self.c, GID, self.pack, "w")
                self.assertEqual(rr.pending_ios(self.c, [GID], "rid"), [])
        self.rules("group g2\n")
        self.assertEqual(rr.pending_ios(self.c, [GID], "rid"), [GID], "规则改了要判变：记号不是恒相同")

    def test_mac_fresh_pack_not_redone(self):
        for body in ("", "group g\n"):
            with self.subTest(rules=bool(body)):
                self.rules(body)
                run = self.root / "mac"; shutil.rmtree(run, ignore_errors=True); (run / "exefs").mkdir(parents=True)
                (run / "exefs/main").write_bytes(bytes(0x40) + bytes.fromhex(BID) + bytes(8))
                (run / "manifest.json").write_text(json.dumps(dict(files={}, **build.rewrite_marks(self.c, GID, run))))
                with mock.patch.object(rr, "static_big", side_effect=AssertionError("刚出完包不该重改写")):   # 重改写一段的第一步：走到它就是判变了
                    self.assertFalse(rr.refresh_mac(self.c, GID, run))

    def test_old_empty_mark_is_redone_once_then_kept(self):
        self.rules("group g\n")
        self.info[GID] = {"ios": {"rewriterId": "rid", "tablesId": ""}}   # 升级前记的
        self.assertEqual(rr.pending_ios(self.c, [GID], "rid"), [GID], "旧记录升级后第一次判变")
        self.info[GID] = {"ios": {"rewriterId": "rid", "tablesId": rr.tables_id(self.c, BID, GID)}}   # check_and_update 写回的
        self.assertEqual(rr.pending_ios(self.c, [GID], "rid"), [], "写回之后不再判变")


if __name__ == "__main__":
    unittest.main()
