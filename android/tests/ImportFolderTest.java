package org.s2arm.android;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

/**
 * 游戏库界面看「放这里导入」用的 ImportFolder（宿主 JDK 真跑，期望都按约定手写）：
 *   ① 给玩家看的位置：存储根下写相对路径 Android/media/&lt;包名&gt;/放这里导入；media 拿不到按包名写约定位置；不在存储根下给绝对路径
 *   ② 文件名里的游戏名：去掉 .s2arm / .img（不分大小写），别的原样
 *   ③ 用 S2Arm 打开落进去的文件名：与 TwoFileImport.receive 真落下的名字逐个相同（过场按它认结论）
 *   ④ 「正在导入」：只认同名一对；导入没成、两件都没变 → 不再说（TwoFileImport 不再试也不再报，不然状态行一直挂着）；
 *      .img 换了 / 成了 → 照常说；只有 .s2arm、隐藏的 .part 不算
 */
public final class ImportFolderTest {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        System.out.println((ok ? "✓ " : "✗ ") + what);
        if (!ok) failures++;
    }

    private static void eq(Object got, Object want, String what) { check(want == null ? got == null : want.equals(got), what + "：" + got); }

    public static void main(String[] args) throws IOException {
        Path tmp = Files.createTempDirectory("s2a-import-folder");
        // ①
        File root = new File("/storage/emulated/0"), media = new File(root, "Android/media/org.s2arm.android");
        eq(ImportFolder.shown(media, root, "org.s2arm.android"), "Android/media/org.s2arm.android/放这里导入", "位置：存储根下写相对路径");
        eq(ImportFolder.shown(null, root, "org.s2arm.android"), "Android/media/org.s2arm.android/放这里导入", "位置：media 拿不到按包名写约定位置");
        eq(ImportFolder.shown(new File("/storage/ABCD-1234/Android/media/x"), root, "x"), "/storage/ABCD-1234/Android/media/x/放这里导入",
            "位置：不在存储根下（SD 卡）给绝对路径");
        // ②
        eq(ImportFolder.gameName("塞外.s2arm"), "塞外", "游戏名：去掉 .s2arm");
        eq(ImportFolder.gameName("Game One.IMG"), "Game One", "游戏名：去掉 .img 不分大小写");
        eq(ImportFolder.gameName("notes.txt"), "notes.txt", "游戏名：别的扩展名原样");
        eq(ImportFolder.gameName(".s2arm"), ".s2arm", "游戏名：只有扩展名时原样");
        // ③ 与 TwoFileImport.receive 真落下的名字比
        File opened = tmp.resolve("opened-media").toFile();
        for (String name : new String[] {"Game.s2arm", "Game.S2ARM", "Game", "dir/sub/Game.s2arm", ".hidden.s2arm", "", null, "a\u0000b.s2arm"}) {
            File got = TwoFileImport.receive(opened, name, new ByteArrayInputStream(new byte[] {1}));
            eq(ImportFolder.openedFile(name), got.getName(), "打开的文件名同 receive（" + name + "）");
            got.delete();
        }
        // ④
        File drop = TwoFileImport.dropDir(tmp.resolve("media").toFile());
        drop.mkdirs();
        File pack = new File(drop, "B.s2arm"), img = new File(drop, "b.img"), lone = new File(drop, "A.s2arm"), part = new File(drop, ".C.s2arm.part");
        Files.write(lone.toPath(), new byte[3]);
        Files.write(part.toPath(), new byte[3]);
        Files.write(new File(drop, "C.img").toPath(), new byte[3]);
        eq(ImportFolder.next(drop), null, "正在导入：只有 .s2arm（A）、隐藏的 .part 配 C.img 都不算");
        Files.write(pack.toPath(), new byte[5]);
        Files.write(img.toPath(), new byte[7]);
        File[] next = ImportFolder.next(drop);
        check(next != null && next[0].equals(pack) && next[1].equals(img), "正在导入：同名一对 B.s2arm + b.img");
        ImportFolder.concluded(pack, false);
        eq(ImportFolder.next(drop), null, "正在导入：B 没成、两件都没变 → 不再说");
        Files.write(img.toPath(), new byte[9]);   // 换了一份 .img（大小变了）
        next = ImportFolder.next(drop);
        check(next != null && next[0].equals(pack), "正在导入：.img 换了 → 照常再说");
        ImportFolder.concluded(pack, false);
        ImportFolder.concluded(pack, true);
        next = ImportFolder.next(drop);
        check(next != null && next[0].equals(pack), "正在导入：成了就忘掉失败记录");
        eq(ImportFolder.next(new File(drop, "missing")), null, "正在导入：文件夹不在 → 没有");
        System.out.println((failures == 0 ? "PASS" : "FAIL") + " ImportFolderTest: " + checks + " checks, " + failures + " failed");
        if (failures != 0) System.exit(1);
    }
}
