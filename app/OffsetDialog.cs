using System;
using System.Drawing;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace CoordPick
{
    /// <summary>
    /// 上位の桁の補い。手書きの表などでは、上位の桁（と負号）を最初の行にだけ書き、後の行では省くことがある。
    /// 「-6000」は「負で、千の位が6」という指定で、数の足し算ではない（-6000 と 555.555 → -6555.555）。
    /// </summary>
    internal static class UpperDigits
    {
        /// <summary>補った値。補えないときは null で、why に理由。</summary>
        public static string Apply(string offset, string value, out string why)
        {
            why = null;
            Match o = Regex.Match(offset.Trim(), @"^(-?)(\d+)$");
            Match v = Regex.Match(value.Trim(), @"^(-?)(\d+)(\.\d+)?$");
            if (!o.Success) { why = "補う値「" + offset + "」が整数でない"; return null; }
            if (!v.Success) { why = "値を数として読めない"; return null; }
            string od = o.Groups[2].Value, vi = v.Groups[2].Value;
            if (v.Groups[1].Value == "-" && o.Groups[1].Value != "-") { why = "値は負なのに、補う値が負でない"; return null; }
            int zeros = od.Length - od.TrimEnd('0').Length;
            if (od.Trim('0') == "") { why = "補う値に上位の桁がない"; return null; }
            if (vi.Length > zeros) { why = "値の整数部が " + vi.Length + " 桁あり、補う値の空いている桁（" + zeros + " 桁）に収まらない"; return null; }
            return o.Groups[1].Value + od.Substring(0, od.Length - vi.Length) + vi + v.Groups[3].Value;
        }

        /// <summary>上の行の値 reference から、整数部 digits 桁の値に補う値の候補を作る（-6541.511, 3 → -6000）。</summary>
        public static string Suggest(string reference, int digits)
        {
            Match r = Regex.Match(reference ?? "", @"^(-?)(\d+)(\.\d+)?$");
            if (!r.Success || r.Groups[2].Value.Length <= digits) return "";
            string d = r.Groups[2].Value;
            string up = d.Substring(0, d.Length - digits);
            if (up.Trim('0') == "") return "";
            return r.Groups[1].Value + up + new string('0', digits);
        }

        public static int IntLen(string value)
        {
            Match v = Regex.Match(value ?? "", @"^-?(\d+)(\.\d+)?$");
            return v.Success ? v.Groups[1].Value.Length : 0;
        }
    }

    internal sealed class OffsetDialog : Form
    {
        private readonly TextBox txtX = new TextBox { Name = "txtOffX", Width = 120 };
        private readonly TextBox txtY = new TextBox { Name = "txtOffY", Width = 120 };

        public string OffX { get { return txtX.Text.Trim(); } }
        public string OffY { get { return txtY.Text.Trim(); } }

        public OffsetDialog(int rows, string x, string y)
        {
            Text = "上位の桁を補う";
            Name = "OffsetDialog";
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = MinimizeBox = false;
            StartPosition = FormStartPosition.CenterParent;
            ClientSize = new Size(470, 230);
            Font = SystemFonts.MessageBoxFont;

            Controls.Add(new Label
            {
                Location = new Point(14, 12), Size = new Size(442, 84),
                Text = "選んだ " + rows + " 行に、省略されている上位の桁を補います。\r\n" +
                       "例: 「-6000」を補うと 555.555 は -6555.555、55.20 は -6055.20 になります（足し算ではありません）。\r\n" +
                       "補わない項目は空欄にしてください。",
            });
            Controls.Add(new Label { Text = "X に補う値:", Location = new Point(14, 106), AutoSize = true });
            txtX.Location = new Point(110, 102); txtX.Text = x;
            Controls.Add(new Label { Text = "Y に補う値:", Location = new Point(14, 140), AutoSize = true });
            txtY.Location = new Point(110, 136); txtY.Text = y;
            Controls.Add(txtX); Controls.Add(txtY);
            var ok = new Button { Text = "補う", Name = "btnOffOk", Location = new Point(270, 186), Size = new Size(88, 30), DialogResult = DialogResult.OK };
            var cancel = new Button { Text = "キャンセル", Name = "btnOffCancel", Location = new Point(368, 186), Size = new Size(88, 30), DialogResult = DialogResult.Cancel };
            Controls.Add(ok); Controls.Add(cancel);
            AcceptButton = ok; CancelButton = cancel;
            FormClosing += (s, e) =>
            {
                if (DialogResult != DialogResult.OK) return;
                foreach (TextBox t in new[] { txtX, txtY })
                {
                    string v = t.Text.Trim();
                    if (v != "" && (!Regex.IsMatch(v, @"^-?\d+$") || v.Trim('-', '0') == "" || !v.EndsWith("0")))
                    {
                        MessageBox.Show(this, "「" + v + "」は使えません。-6000 や 500 のように、下の桁を 0 にした整数で入力してください。", Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                        t.Focus();
                        e.Cancel = true;
                        return;
                    }
                }
                if (OffX == "" && OffY == "") { e.Cancel = true; txtX.Focus(); }
            };
        }
    }
}
