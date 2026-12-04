package org.s2arm.android;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * 两件套导入（通用 App，与 iOS 同一份格式）：玩家把 &lt;名字&gt;.s2arm + &lt;名字&gt;.img 放进
 * getExternalMediaDirs()[0]/放这里导入/（文件管理器、电脑 USB 都看得到，App 读写免权限），App 启动 / 回前台时扫。
 * 一对配上：.s2arm 由原生 s2a_s2arm_stage（runtime/src/pack_apply.c，与 iOS 共用解压 / tar / IMG 目录表）解进私有暂存目录并与 .img 配对；
 * .img 同卷改名到 &lt;media&gt;/games/&lt;程序号&gt;/game.img（不拷字节）；暂存目录按 A0 安装事务（GameInstall）装进 files/games/&lt;程序号&gt;/revisions/，
 * 版本目录里的 game.img 是指向媒体目录那份的链接（GameInstall.linkImage）。成功后 .s2arm 删掉，导入文件夹清空；失败两件都原样留着。
 * 结果码见 {@link Code}。没有安卓类型，宿主 JDK 单测直接跑。
 */
final class TwoFileImport {
    static final String DROP = "放这里导入";
    static final String HOST_ABI = "android-arm64";
    static final String STAGE = "import-s2arm";   // 私有 files/ 下的暂存目录（与 games/ 同卷）

    /** 导入结果码（界面按码给提示；原生 s2a_s2arm_stage 给的码同这一套）。 */
    static final class Code {
        static final String OK = "ok", MISSING_IMG = "missing_img", MISSING_S2ARM = "missing_s2arm", PAIR_MISMATCH = "pair_mismatch",
            FORMAT_UNSUPPORTED = "format_unsupported", ABI_MISMATCH = "abi_mismatch", APP_TOO_OLD = "app_too_old",
            PACK_TOO_OLD = "pack_too_old",   // 包的改写约定比 App 旧：回电脑端用新版重出（更新 App 没用）
            NO_SPACE = "no_space", BAD_FILE = "bad_file";
        private Code() { }
    }

    static final class Result {
        final String code, titleId, file, detail;
        final long needBytes;   // no_space：还差多少字节（界面说「要腾出多少」）；0 = 不知道 / 不是空间不够
        Result(String code, String titleId, String file, String detail) { this(code, titleId, file, detail, 0); }
        Result(String code, String titleId, String file, String detail, long needBytes) {
            this.code = code; this.titleId = titleId == null ? "" : titleId; this.file = file; this.detail = detail == null ? "" : detail;
            this.needBytes = Math.max(0, needBytes);
        }
        @Override public String toString() { return "Two-file import " + code + " " + titleId + " " + file + (detail.isEmpty() ? "" : ": " + detail); }
    }

    /** 原生解开一步（NativeBridge.stageS2arm）：返回 {码, 游戏号, 原因[, 还差字节]}。img 为 null = 还没找到 .img。 */
    interface Stager { String[] stage(File s2arm, File img, File stageDir) throws IOException; }

    interface Listener {
        void result(Result result, GameInstall.Result installed);
        /** 配上一对、开始解开之前（界面「正在导入 X」）：两个文件名与合计字节数。名字不同、按游戏号配上的一对也报。 */
        default void onImportStart(String s2armName, String imgName, long bytes) { }
    }

    // 失败过的文件（路径 → 大小:修改时间）：没变就不再整份解压 / 再报一次（同 iOS pack_apply.c scan_failed_*）；换了文件或还在拷而变大照常再试
    private static final Map<String, String> failed = new HashMap<>();

    private TwoFileImport() { }

    static File dropDir(File media) { return new File(media, DROP); }

    /** 扫一遍导入文件夹。media = getExternalMediaDirs()[0]，privateFiles = getFilesDir()。导入文件夹不在就建（玩家要看得到）。 */
    static void scan(File media, File privateFiles, Stager stager, GameInstall.Progress progress, Listener listener) {
        File drop = dropDir(media);
        if (!drop.isDirectory() && !drop.mkdirs()) return;
        File[] all = drop.listFiles(f -> f.isFile() && !f.getName().startsWith("."));
        if (all == null || all.length == 0) return;
        Arrays.sort(all);
        List<File> packs = new ArrayList<>(), images = new ArrayList<>();
        for (File f : all) {
            if (f.getName().toLowerCase(Locale.ROOT).endsWith(".s2arm")) packs.add(f);
            else if (imageTitle(f) != null) images.add(f);   // 认文件头不认扩展名（同 iOS：改了名也认）
        }
        Set<File> claimed = new HashSet<>();
        // 没有同名 .img 的 .s2arm 按头里的游戏号找：导入文件夹里任何一份 .img 变了（新放进来 / 换了）都要再试，所以它的失败记录带上全部 .img
        StringBuilder allImages = new StringBuilder();
        for (File img : images) allImages.append(img.getPath()).append(':').append(stamp(img)).append(';');
        String anyImage = allImages.toString();
        for (File pack : packs) {
            File img = sibling(pack, images);
            String with = img == null ? anyImage : img.getPath() + ":" + stamp(img);
            if (unchangedFailure(pack, with)) { if (img != null) claimed.add(img); continue; }
            File stage = new File(new File(privateFiles, STAGE), "stage");
            GameInstall.deleteTree(stage);
            try {
                if (img != null) listener.onImportStart(pack.getName(), img.getName(), pack.length() + img.length());
                String[] r = stager.stage(pack, img, stage);
                if (Code.MISSING_IMG.equals(r[0]) && img == null) {   // 名字对不上：按头里的游戏号找一份没人认领的
                    for (File other : images)
                        if (!claimed.contains(other) && r[1].equals(imageTitle(other))) { img = other; break; }
                    if (img != null) {
                        listener.onImportStart(pack.getName(), img.getName(), pack.length() + img.length());
                        GameInstall.deleteTree(stage); r = stager.stage(pack, img, stage);
                    }
                }
                if (img != null) claimed.add(img);
                if (!Code.OK.equals(r[0])) { fail(listener, pack, with, r[0], r[1], r[2], r.length > 3 ? parseBytes(r[3]) : 0); continue; }
                install(media, privateFiles, pack, img, with, stage, r[1], progress, listener);
            } catch (IOException | RuntimeException error) {
                if (img != null) claimed.add(img);
                fail(listener, pack, with, Code.BAD_FILE, "", String.valueOf(error.getMessage()));
            } finally {
                GameInstall.deleteTree(stage);
                new File(stage.getPath() + ".tar").delete();
            }
        }
        for (File img : images)   // 只有 .img：留着等 .s2arm（放进来或用 S2Arm 打开）
            if (!claimed.contains(img) && !unchangedFailure(img, ""))
                fail(listener, img, "", Code.MISSING_S2ARM, imageTitle(img), "把同名的 .s2arm 也放进「" + DROP + "」，或用 S2Arm 打开它");
    }

    private static void install(File media, File privateFiles, File pack, File img, String with, File stage, String titleId,
            GameInstall.Progress progress, Listener listener) {
        File gameDir = new File(new File(media, "games"), titleId), target = new File(gameDir, BootContract.IMAGE),
            previous = new File(gameDir, BootContract.IMAGE + ".prev");
        // 旧的 game.img 先改名留作退路：新的一对装不上时换回去，上一版照常能玩
        boolean hadOld = target.exists();
        if ((!gameDir.isDirectory() && !gameDir.mkdirs()) || (hadOld && !previous.delete() && previous.exists())
                || (hadOld && !target.renameTo(previous)) || !img.renameTo(target)) {
            if (hadOld && !target.exists()) previous.renameTo(target);
            fail(listener, pack, with, Code.BAD_FILE, titleId, "不能把 " + img.getName() + " 挪到 " + target + "（与导入文件夹不在同一卷？）");
            return;
        }
        try {
            GameInstall.Result installed = GameInstall.install(new File(privateFiles, "games"),
                GameInstall.withImage(GameInstall.directory(stage), target), progress);
            if (!pack.delete()) System.err.println("S2Arm: imported " + pack + " but could not delete it");
            previous.delete();
            failed.remove(pack.getPath());
            listener.result(new Result(Code.OK, titleId, pack.getName(), ""), installed);
        } catch (GamePack.BadPack | BootContract.BadGame | IOException | RuntimeException error) {
            if (!target.renameTo(img)) System.err.println("S2Arm: could not move " + target + " back to " + img);
            if (hadOld) previous.renameTo(target);
            String message = String.valueOf(error.getMessage());
            boolean full = noSpace(error);
            // 装进游戏库这步写满：要的是暂存目录这么多，减去现在的可用空间；估算说够（别的进程同时在写）给 64 MiB
            long need = full ? treeBytes(stage) - new File(privateFiles, "games").getUsableSpace() : 0;
            fail(listener, pack, with, full ? Code.NO_SPACE : Code.BAD_FILE, titleId, message, full ? Math.max(need, 64L << 20) : 0);
        }
    }

    private static boolean noSpace(Throwable error) {
        for (Throwable e = error; e != null; e = e.getCause())
            if (e.getMessage() != null && (e.getMessage().contains("ENOSPC") || e.getMessage().contains("No space left"))) return true;
        return false;
    }

    // with：这次和它一起试的 .img 的身份（同名那份；没有同名的 = 导入文件夹里全部 .img）
    private static void fail(Listener listener, File file, String with, String code, String titleId, String detail) {
        fail(listener, file, with, code, titleId, detail, 0);
    }

    private static void fail(Listener listener, File file, String with, String code, String titleId, String detail, long needBytes) {
        failed.put(file.getPath(), stamp(file) + "|" + with);
        listener.result(new Result(code, titleId, file.getName(), detail, Code.NO_SPACE.equals(code) ? needBytes : 0), null);
    }

    private static long parseBytes(String s) {
        try { return Long.parseLong(s.trim()); } catch (NumberFormatException bad) { return 0; }
    }

    private static long treeBytes(File dir) {
        long[] sum = {0};
        try (java.util.stream.Stream<java.nio.file.Path> walk = Files.walk(dir.toPath())) {
            walk.filter(Files::isRegularFile).forEach(p -> sum[0] += p.toFile().length());
        } catch (IOException | RuntimeException unreadable) {
            return 0;
        }
        return sum[0];
    }

    private static boolean unchangedFailure(File file, String with) {
        String was = failed.get(file.getPath());
        return was != null && was.equals(stamp(file) + "|" + with);
    }

    private static String stamp(File f) { return f.length() + ":" + f.lastModified(); }

    /** 同名的 .img（&lt;名字&gt;.s2arm ↔ &lt;名字&gt;.img，不分大小写）。 */
    private static File sibling(File pack, List<File> images) {
        String base = pack.getName().substring(0, pack.getName().length() - ".s2arm".length());
        for (File img : images)
            if (img.getName().equalsIgnoreCase(base + ".img")) return img;
        return null;
    }

    /** IMG 头里的游戏号（大写）；不是 S2AIMG01 返回 null。 */
    static String imageTitle(File f) {
        byte[] h = new byte[32];
        try (InputStream in = new java.io.FileInputStream(f)) {
            for (int got = 0, n; got < h.length; got += n)
                if ((n = in.read(h, got, h.length - got)) <= 0) return null;
        } catch (IOException unreadable) {
            return null;
        }
        if (!new String(h, 0, 8, StandardCharsets.US_ASCII).equals("S2AIMG01")) return null;
        return new String(h, 16, 16, StandardCharsets.US_ASCII).toUpperCase(Locale.ROOT);
    }

    /** 用 S2Arm 打开的 .s2arm（ACTION_VIEW / ACTION_SEND）：先写成导入文件夹里的隐藏 .part，写完改名，扫描不会读到半个。→ 落下的文件 */
    static File receive(File media, String displayName, InputStream in) throws IOException {
        File drop = dropDir(media);
        if (!drop.isDirectory() && !drop.mkdirs()) throw new IOException("cannot create " + drop);
        String name = displayName == null ? "" : new File(displayName).getName().replace('\u0000', '_');
        if (name.isEmpty() || name.startsWith(".")) name = "opened" + name;
        if (!name.toLowerCase(Locale.ROOT).endsWith(".s2arm")) name += ".s2arm";
        File part = new File(drop, "." + name + ".part"), out = new File(drop, name);
        try {
            Files.copy(in, part.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            Files.move(part.toPath(), out.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        } finally {
            part.delete();
        }
        return out;
    }
}
