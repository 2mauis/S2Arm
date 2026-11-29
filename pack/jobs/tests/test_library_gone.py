# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 S2Arm contributors
"""11-29 新候选「游戏库离线」验收：游戏库文件夹在作业中途被挪走 / 改名 / 删掉，作业层不把库根建回原处（core.make_dirs）。
期望按规则手写：三种消失方式各跑一遍——往库里建目录报 library_offline、原路径一直不存在；私有目录照常建；
建库（create_root）照常把玩家选的文件夹建出来。解内置引擎退回私有目录见 test_engine_heal（同样三种）。"""
import os
import shutil

from jobcase import JobCase

import layout
from core import Context, Failure, make_dirs


def gone(lib, how):
    """让游戏库按 how 消失：moved = 挪进别的文件夹、renamed = 原地改名、deleted = 删掉"""
    if how == "moved":
        (lib.parent / "elsewhere").mkdir(exist_ok=True)
        os.rename(lib, lib.parent / "elsewhere" / lib.name)
    elif how == "renamed":
        os.rename(lib, lib.with_name(lib.name + " 改名"))
    else:
        shutil.rmtree(lib)


class LibraryGoneTests(JobCase):
    def test_make_dirs_never_recreates_a_vanished_library(self):
        for how in ("moved", "renamed", "deleted"):
            with self.subTest(how):
                c = Context(dict(self.request, taskId=f"gone-{how}", operation="catalog"))
                lib = c.library
                self.assertTrue(lib.is_dir())
                gone(lib, how)
                for target in (lib / "games" / "x" / "cache", layout.games_root(c, lib) / "y"):
                    with self.assertRaises(Failure) as e:
                        make_dirs(target)
                    self.assertEqual(e.exception.code, "library_offline")
                self.assertFalse(lib.exists())
                self.assertTrue(make_dirs(c.private / "cache" / how / "a").is_dir())   # 私有目录照常建
                make_dirs(lib, create_root=True)   # 建库：玩家选的文件夹，照常建出来（下一轮用例要它在）
                self.assertTrue(lib.is_dir())



class MakeDirsEquivalenceTests(JobCase):
    def test_same_tree_and_modes_as_mkdir_parents_when_roots_present(self):
        """库根都在时 make_dirs 和原来的 path.mkdir(parents=True, …) 行为逐项一样：同一组相对路径（多级、已存在的中间级、mode=0o700、
        exist_ok=False）分别在库里用 make_dirs、在库外对照目录用 mkdir(parents=True) 建，期望（手写）：两边建出的目录集合相同、
        每个目录的权限位相同（同一 umask 下）、返回值是传入的路径；exist_ok=False 对已存在的目录两边都抛 FileExistsError"""
        import stat as st
        lib = self.c.library
        ref = self.root / "对照"
        ref.mkdir()
        cases = [(("a", "b", "c"), {}), (("a", "b", "d"), {}), (("x",), {"mode": 0o700}), (("y", "z"), {"mode": 0o700}), (("a",), {})]
        for parts, kw in cases:
            got = make_dirs(lib.joinpath("等价", *parts), **kw)
            self.assertEqual(got, lib.joinpath("等价", *parts))
            ref.joinpath("等价", *parts).mkdir(parents=True, exist_ok=True, **kw)
        def tree(base):
            return {p.relative_to(base).as_posix(): st.S_IMODE(p.stat().st_mode) for p in base.rglob("*") if p.is_dir()}
        self.assertEqual(tree(lib / "等价"), tree(ref / "等价"))
        self.assertGreater(len(tree(lib / "等价")), 5)
        with self.assertRaises(FileExistsError):
            make_dirs(lib / "等价" / "a", exist_ok=False)
        with self.assertRaises(FileExistsError):
            (ref / "等价" / "a").mkdir(parents=True, exist_ok=False)
        new = make_dirs(lib / "等价" / "新" / "一级", exist_ok=False)   # 不存在时 exist_ok=False 照常建
        self.assertTrue(new.is_dir())
