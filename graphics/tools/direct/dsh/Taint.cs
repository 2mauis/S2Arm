// 片元着色器里「采样结果只流向颜色输出 RGB」的贴图槽（反射 tex_color_only，宿主 nvn_mtl.m fb_prepare_depth_tid 用）。
// 为什么要：同一遍里采样本遍深度附件，宿主要断遍 + 整张拷深度（#387）。只画深度的遍（这一笔一个颜色都不写）里，若采样结果只进颜色的 RGB，
//   读出的值没有任何去处，拷贝白做。12-02 01006BB00C6F0000：特效粒子在 2048² 阴影图那遍里按槽 15 做阴影比较采样，结果只写颜色 RGB，每笔断遍 + 拷 2048²
//   （D-TWYG / D-FNBJ：A16 尖峰窗每帧约 11 次、iPad 砍草约 70 次）。
// 判法（在 SPIRV-Cross 出的原始 MSL 上，main0 函数体内；保守：拿不准一律算「有去处」，槽不进表）：
//   ① 种子：对槽 <reg> 的贴图成员 spvDescriptorSet0.<名>，出现它的每一句都必须是「左值 = 右值;」，左值是临时量 _N（可带 .分量 / [下标]），种子 = 这些左值；
//      出现在别的句式里（作参数单独成句、在条件里、写进输出 / 设备内存等）→ 这个槽不进表
//   ② 传播到不动点：右值里提到任一污染量的赋值，左值（_N，带分量 / 下标的也按整个 _N 算）也污染
//   ③ 去处：污染量出现在 if / while / for / switch / return 的条件里、出现在非「_N = …」也非「out.<颜色成员>.<x|y|z 中若干> = …」的句子里
//      （写颜色的 w / 整个颜色、写深度 / 样本掩码 / 别的输出、设备内存、原子、函数调用语句、discard 条件……）→ 不进表
//   只有颜色输出（[[color(n)]]）的 x / y / z 分量可以收污染值：alpha 会被 Alpha 测试读，算去处。
//   函数体里一旦出现 goto / 指针写（->、* 解引用赋值）/ 局部函数调用语句，整份不出表（空表）。
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using static S2A.Dsh.Py;

namespace S2A.Dsh
{
    public static class DshTaint
    {
        static readonly Regex Ident = R(@"\b_\d+\b");
        static readonly Regex Head = R(@"^\s*(?:else\s+)?(if|while|for|switch)\s*\(");
        static readonly Regex Assign = R(@"^\s*(?:(?:const\s+)?[A-Za-z_][\w<>, ]*?\s+)?(_\d+)((?:\.[xyzw]+|\[[^\]]*\])*)\s*(?:[-+*/%&|^]|<<|>>)?=(?!=)\s*(.*)$", RegexOptions.Singleline);
        static readonly Regex OutColor = R(@"^\s*out\.(m_\d+)\.([xyzw]+)\s*=(?!=)\s*(.*)$", RegexOptions.Singleline);
        static readonly Regex SideEffect = R(@"\batomic_|\.write\(|\.atomic_|\bfence\b|->");   // 右值里带写内存的调用：污染值会写出去
        static readonly Regex Decl = R(@"^\s*(?:const\s+)?[A-Za-z_][\w<>, ]*?\s+_\d+(?:\[[^\]]*\])?\s*$");

        /// <summary>→ 采样结果只流向颜色输出 RGB 的贴图槽（升序；拿不准的槽不列）</summary>
        public static List<long> ColorOnlyTex(string msl, JsonArray bindings)
        {
            var res = new List<long>();
            int i0 = msl.IndexOf("fragment main0_out main0(", System.StringComparison.Ordinal);
            if (i0 < 0) return res;
            int h1 = msl.IndexOf(")\n{", i0, System.StringComparison.Ordinal);
            if (h1 < 0) return res;
            int b0 = h1 + 2;
            int depth = 0, b1 = -1;
            for (int k = b0; k < msl.Length; k++) { if (msl[k] == '{') depth++; else if (msl[k] == '}' && --depth == 0) { b1 = k; break; } }
            if (b1 < 0) return res;
            string body = msl.Substring(b0 + 1, b1 - b0 - 1);
            if (Regex.IsMatch(body, @"\bgoto\b|->|^\s*\*", RegexOptions.Multiline)) return res;
            var colors = new HashSet<string>();
            var os = Search(@"struct main0_out\s*\{(.*?)\};", msl, RegexOptions.Singleline);
            if (os.Success) foreach (Match m in All(@"\b(m_\d+)\s*\[\[color\(\d+\)", os.Groups[1].Value)) colors.Add(m.Groups[1].Value);
            var stmts = Split(body);
            if (stmts == null) return res;
            var tex = new SortedDictionary<long, List<string>>();
            foreach (var b in bindings)
                if (b is JsonObject o && o["kind"] is JsonNode k && (string)k == "tex" && o["msl_name"] is JsonNode n && o["reg"] is JsonNode r && !string.IsNullOrEmpty((string)n))
                {
                    if (!tex.TryGetValue((long)r, out var l)) tex[(long)r] = l = new List<string>();
                    l.Add((string)n);
                }
            foreach (var (reg, names) in tex)
                if (ColorOnly(stmts, names, colors)) res.Add(reg);
            return res;
        }

        // 句子：按 ; { } 切，再把句首的 if / while / for / switch (条件) 拆成单独的「条件句」（括号配平）
        static List<(bool cond, string text)> Split(string body)
        {
            var raw = new List<string>(); var sb = new StringBuilder(); int par = 0;
            foreach (char c in body)
            {
                if (c == '(') par++; else if (c == ')') par--;
                if (par == 0 && (c == ';' || c == '{' || c == '}')) { raw.Add(sb.ToString()); sb.Clear(); continue; }
                sb.Append(c);
            }
            raw.Add(sb.ToString());
            var res = new List<(bool, string)>();
            foreach (var s0 in raw)
            {
                string s = s0;
                while (true)
                {
                    var h = Head.Match(s);
                    if (!h.Success) { var e = Regex.Match(s, @"^\s*else\b"); if (e.Success) { s = s[e.Length..]; continue; } break; }
                    int p = h.Index + h.Length - 1, d = 0, q = -1;
                    for (int k = p; k < s.Length; k++) { if (s[k] == '(') d++; else if (s[k] == ')' && --d == 0) { q = k; break; } }
                    if (q < 0) return null;
                    res.Add((true, s.Substring(p, q - p + 1))); s = s[(q + 1)..];
                }
                if (s.Trim().Length > 0) res.Add((false, s));
            }
            return res;
        }

        static bool Mentions(string s, HashSet<string> taint)
        {
            foreach (Match m in Ident.Matches(s)) if (taint.Contains(m.Value)) return true;
            return false;
        }

        static bool ColorOnly(List<(bool cond, string text)> stmts, List<string> names, HashSet<string> colors)
        {
            var taint = new HashSet<string>();
            foreach (var (cond, s) in stmts)
            {
                if (!names.Any(n => Regex.IsMatch(s, @"\bspvDescriptorSet0\." + Regex.Escape(n) + @"\b"))) continue;
                if (cond) return false;
                var a = Assign.Match(s);
                if (!a.Success) return false;
                taint.Add(a.Groups[1].Value);
            }
            if (taint.Count == 0) return false;   // 这个槽在 main0 里没有可认的采样：不判
            for (bool changed = true; changed;)
            {
                changed = false;
                foreach (var (cond, s) in stmts)
                {
                    if (cond) continue;
                    var a = Assign.Match(s);
                    if (a.Success && !taint.Contains(a.Groups[1].Value) && Mentions(a.Groups[2].Value + a.Groups[3].Value, taint)) { taint.Add(a.Groups[1].Value); changed = true; }
                }
            }
            foreach (var (cond, s) in stmts)
            {
                if (!Mentions(s, taint)) continue;
                if (cond) return false;
                if (Decl.IsMatch(s)) continue;
                var a = Assign.Match(s);
                if (a.Success && !SideEffect.IsMatch(a.Groups[3].Value)) continue;
                if (a.Success) return false;
                var o = OutColor.Match(s);
                if (o.Success && colors.Contains(o.Groups[1].Value) && !o.Groups[2].Value.Contains('w')) continue;
                return false;
            }
            return true;
        }
    }
}
