package org.s2arm.android;

import java.io.File;
import java.util.Arrays;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * 游戏库界面看「放这里导入」文件夹（TwoFileImport.DROP）用的几件事：给玩家看的位置、文件名里的游戏名、
 * 「用 S2Arm 打开」落进去的文件名、状态行要不要说「正在导入 X」。没有安卓类型，宿主 JDK 单测直接跑（ImportFolderTest）。
 */
final class ImportFolder {
    // 导入没成的同名一对（.s2arm 路径 → 两个文件当时的大小:修改时间）。TwoFileImport 对没变过的失败不再试、也不再报结论，
    //   界面照这份记录不再说「正在导入」，否则状态行会一直挂着；换了文件 / 还在拷而变大照常再说（同 TwoFileImport.failed 的口径）
    private static final Map<String, String> failed = new ConcurrentHashMap<>();

    private ImportFolder() { }

    /** 给玩家看的位置：在手机存储根下就写相对路径（Android/media/&lt;包名&gt;/放这里导入），media 拿不到就按包名写约定位置。 */
    static String shown(File media, File storageRoot, String packageName) {
        if (media == null) return "Android/media/" + packageName + "/" + TwoFileImport.DROP;
        String drop = TwoFileImport.dropDir(media).getPath(), root = storageRoot == null ? null : storageRoot.getPath() + "/";
        return root != null && drop.startsWith(root) ? drop.substring(root.length()) : drop;
    }

    /** 「&lt;名字&gt;.s2arm」「&lt;名字&gt;.img」→「&lt;名字&gt;」（不分大小写）；别的扩展名原样返回。 */
    static String gameName(String file) {
        String lower = file.toLowerCase(Locale.ROOT);
        for (String ext : new String[] {".s2arm", ".img"})
            if (lower.endsWith(ext) && lower.length() > ext.length()) return file.substring(0, file.length() - ext.length());
        return file;
    }

    /** 用 S2Arm 打开时落进导入文件夹的文件名：与 TwoFileImport.receive 同一条规则（ImportFolderTest 拿 receive 的真结果比对）。 */
    static String openedFile(String displayName) {
        String name = displayName == null ? "" : new File(displayName).getName().replace('\u0000', '_');
        if (name.isEmpty() || name.startsWith(".")) name = "opened" + name;
        if (!name.toLowerCase(Locale.ROOT).endsWith(".s2arm")) name += ".s2arm";
        return name;
    }

    /** 导入文件夹里下一对要导入的同名文件 {.s2arm, .img}（按文件名排序，同 TwoFileImport.scan）；没变过的失败跳过；没有返回 null。 */
    static File[] next(File drop) {
        File[] all = drop.listFiles(f -> f.isFile() && !f.getName().startsWith("."));
        if (all == null) return null;
        Arrays.sort(all);
        for (File pack : all) {
            if (!pack.getName().toLowerCase(Locale.ROOT).endsWith(".s2arm")) continue;
            File img = image(pack, all);
            if (img != null && !stamp(pack, img).equals(failed.get(pack.getPath()))) return new File[] {pack, img};
        }
        return null;
    }

    /** 一份 .s2arm 的结论到了（在 GameLibrary 的工作线程上，文件还在原处）：没成就记下这一对当时的样子，成了就忘掉。 */
    static void concluded(File pack, boolean ok) {
        if (ok) { failed.remove(pack.getPath()); return; }
        File[] all = pack.getParentFile() == null ? null : pack.getParentFile().listFiles();
        File img = all == null ? null : image(pack, all);
        failed.put(pack.getPath(), img == null ? "" : stamp(pack, img));
    }

    private static File image(File pack, File[] all) {
        String want = gameName(pack.getName()) + ".img";
        for (File f : all) if (f.isFile() && f.getName().equalsIgnoreCase(want)) return f;
        return null;
    }

    private static String stamp(File pack, File img) {
        return pack.length() + ":" + pack.lastModified() + "|" + img.length() + ":" + img.lastModified();
    }
}
