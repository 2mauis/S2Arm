using LibHac.Fs.Fsa;
using LibHac.Fs.Shim;
using System;
using System.IO;
using System.Linq;
using AccountManager = Ryujinx.HLE.HOS.Services.Account.Acc.AccountManager;

namespace S2A.Services.Tests
{
    // 存档位置里放着存档管理导出的 .s2asave（#2216，SaveFolder.cs IsBackup）：它是备份包、不是原生存档。
    //   真 Horizon 存档服务、合成程序号（不要游戏数据，同 LocalPlayerTest）。期望按规则手写：起局不因它读入、不拿它当存档、退出写回不删它
    public static partial class Program
    {
        [SoloTest("--save-folder-backup", Booted = true)]
        private static void SaveFolderBackup()
        {
            const ulong Pid = 0x0100000000221600;
            var acc = Host.Device.System.AccountManager;
            var hc = Host.Device.System.LibHacHorizonManager.RyujinxClient;
            string t = Path.Combine(Path.GetTempPath(), $"s2a_savefolder_backup_{Environment.ProcessId}");
            if (Directory.Exists(t)) Directory.Delete(t, true);
            string folder = Path.Combine(t, "SaveData"), state = Path.Combine(Ryujinx.Common.Configuration.AppDataManager.BaseDirPath, SaveFolder.StateFile);
            string bakF = Path.Combine(folder, "备份.s2asave");
            byte[] bak = [0x50, 0x4b, 3, 4, 8, 8, 8];
            acc.OpenUser(AccountManager.DefaultUserId);
            Environment.SetEnvironmentVariable("S2A_SAVE_FOLDER", folder);
            string Dir(string name, params (string rel, byte[] data)[] files)
            {
                string d = Path.Combine(t, name);
                if (Directory.Exists(d)) Directory.Delete(d, true);
                foreach (var (rel, data) in files) { string f = Path.Combine(d, rel); Directory.CreateDirectory(Path.GetDirectoryName(f)); File.WriteAllBytes(f, data); }
                return d;
            }
            string Read(string path)
            {
                var u = acc.LastOpenedUser.UserId;
                if (hc.Fs.MountSaveData("s2asb"u8, new LibHac.Ncm.ApplicationId(Pid), new LibHac.Fs.UserId((ulong)u.High, (ulong)u.Low)).IsFailure()) return "无存档";
                try
                {
                    if (hc.Fs.OpenFile(out LibHac.Fs.FileHandle h, System.Text.Encoding.UTF8.GetBytes("s2asb:/" + path + "\0"), LibHac.Fs.OpenMode.Read).IsFailure()) return "缺";
                    hc.Fs.GetFileSize(out long size, h).ThrowIfFailure();
                    byte[] buf = new byte[size]; hc.Fs.ReadFile(h, 0, buf).ThrowIfFailure(); hc.Fs.CloseFile(h);
                    return string.Join(",", buf);
                }
                finally { hc.Fs.Unmount("s2asb"u8); }
            }
            void Played(byte b) => Saves.SeedFrom(Host.Device, Pid, [("account", Dir("played", ("game.sav", [b])))]);   // 游戏存了一次
            void Launch()
            {
                SaveFolder.SelectUser(Host.Device, Pid);
                Ryujinx.HLE.Loaders.Processes.ProcessLoaderHelper.EnsureSaveData(Host.Device, new LibHac.Ncm.ApplicationId(Pid),
                    new LibHac.Common.BlitStruct<LibHac.Ns.ApplicationControlProperty>(1)).ThrowIfFailure();
                SaveFolder.ReadIn(Host.Device, Pid);
            }
            string Out(string rel) => File.Exists(Path.Combine(folder, rel)) ? string.Join(",", File.ReadAllBytes(Path.Combine(folder, rel))) : "缺";
            string Bak() => File.Exists(bakF) && File.ReadAllBytes(bakF).AsSpan().SequenceEqual(bak) ? "在" : "没了";
            File.Delete(state);

            // ① 第 1 局存 5、正常退出写回；第 2 局存 9、被系统结束（没写回）；玩家放进备份包；第 3 局
            Launch(); Played(5); SaveFolder.WriteBack(Host.Device);
            Launch(); Played(9);
            File.WriteAllBytes(bakF, bak);
            Launch();
            string r1 = Read("game.sav");
            SaveFolder.WriteBack(Host.Device);
            Check("放进备份包：没写回的进度不被上次写回的旧档盖掉；写回带着新进度、备份包还在", "起局 9；写回 9、备份包在", $"起局 {r1}；写回 {Out("save/game.sav")}、备份包{Bak()}");
            Launch(); string r1b = Read("game.sav");
            Check("写回后再起局：照旧不读入", "9", r1b);

            // ② 存档位置里只有备份包（玩家清空了它，只放备份）
            Directory.Delete(folder, true); Directory.CreateDirectory(folder); File.WriteAllBytes(bakF, bak); File.Delete(state);
            Launch();
            string r2 = Read("game.sav"), r2j = Read("备份.s2asave");
            SaveFolder.WriteBack(Host.Device);
            Check("只有备份包：当前存档不动、备份包没当成存档文件；写回后备份包还在", "存档 9、存档里没有备份包；写回 9、备份包在", $"存档 {r2}、存档里{(r2j == "缺" ? "没有备份包" : "有备份包 " + r2j)}；写回 {Out("save/game.sav")}、备份包{Bak()}");

            // ③ 旧版把备份包算进摘要记下的（读入后没正常退出）：升级后第一次起局沿用当前存档，记录改成新格式
            Dir("SaveData", ("save/game.sav", [5]), ("备份.s2asave", bak));
            File.WriteAllText(state, OldDigest(folder));
            Launch();
            Check("旧记录算了备份包：沿用当前存档、记录改成新格式", "9、新格式", $"{Read("game.sav")}、{(File.ReadAllText(state).Trim() == SaveFolder.Digest(folder) ? "新格式" : "旧格式")}");

            // ④ 裸存档旁边放着备份包：存档照常读入，备份包不进游戏存档；⑤ 对照：真放了新存档照常读入
            Dir("SaveData", ("game.sav", [4]), ("备份.s2asave", bak));
            Launch();
            Check("裸存档旁边有备份包：读入存档、备份包不进游戏存档", "4、缺", $"{Read("game.sav")}、{Read("备份.s2asave")}");
            Dir("SaveData", ("save/game.sav", [7]));
            Launch();
            Check("对照：真放了新存档照常读入", "7", Read("game.sav"));

            Environment.SetEnvironmentVariable("S2A_SAVE_FOLDER", null);
            File.Delete(state);
            Directory.Delete(t, true);

            // 旧版摘要（把备份包也算进去）的写法，照 v0.6.12 手抄，不调被测实现
            static string OldDigest(string dir)
            {
                var sb = new System.Text.StringBuilder();
                foreach (string rel in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories).Select(f => Path.GetRelativePath(dir, f)).OrderBy(x => x, StringComparer.Ordinal))
                {
                    byte[] b = File.ReadAllBytes(Path.Combine(dir, rel));
                    sb.Append(rel).Append('\t').Append(b.Length).Append('\t').Append(Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(b))).Append('\n');
                }
                return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(sb.ToString())));
            }
        }
    }
}
