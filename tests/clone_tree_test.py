#!/usr/bin/env python3
"""pack/jobs/core.clone_tree：真机测试链收资源包（ipa.adopt_product）把整棵资源包克隆进游戏库。
期望手写：内容、相对路径与源一致；源里有软链时逐文件跟随软链拷成实体（同改前 copytree 的口径），不把软链原样留进游戏库"""
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pack" / "jobs"))
import core  # noqa: E402


def tree(root):
    return {p.relative_to(root).as_posix(): (p.is_symlink(), p.read_bytes() if p.is_file() else None) for p in sorted(Path(root).rglob("*"))}


class CloneTree(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory(); self.d = Path(self.td.name)
        src = self.d / "src"; (src / "shaders/direct/pipelines").mkdir(parents=True)
        for i in range(300): (src / f"shaders/direct/pipelines/{i:04d}.bin").write_bytes(bytes([i % 256]) * (i + 1))
        (src / "index.tsv").write_text("a\t1\tx\n"); (src / "空.bin").write_bytes(b"")
        self.src = src

    def tearDown(self): self.td.cleanup()

    def test_whole_tree_arrives_with_same_bytes(self):
        whole = core.clone_tree(self.src, self.d / "out")
        self.assertEqual(tree(self.d / "out"), tree(self.src))
        if sys.platform == "darwin":   # Mac 临时目录在 APFS 系统卷上：整棵一次克隆成
            self.assertTrue(whole)

    def test_symlink_in_source_is_copied_as_content(self):
        (self.d / "outside.bin").write_bytes(b"real")
        os.symlink(self.d / "outside.bin", self.src / "link.bin")
        self.assertFalse(core.clone_tree(self.src, self.d / "out"))
        got = self.d / "out" / "link.bin"
        self.assertFalse(got.is_symlink()); self.assertEqual(got.read_bytes(), b"real")


if __name__ == "__main__":
    unittest.main()
