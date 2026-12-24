using System;
using System.Drawing;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace CoordPick
{
    /// <summary>選んだ行（複数可）の1つの項目を、まとめて同じ値にするときの入力。</summary>
    internal sealed class SameValueDialog : Form
    {
        /// <summary>項目（グリッドの列名）と表示名。</summary>
        public static readonly string[][] Items =
        {
            new[] { "no", "点番号" }, new[] { "name_raw", "点名" }, new[] { "x", "X" }, new[] { "y", "Y" },
        };

        private readonly ComboBox cmb = new ComboBox { Name = "cmbSameCol", DropDownStyle = ComboBoxStyle.DropDownList, Width = 120 };
        private readonly TextBox txt = new TextBox { Name = "txtSameValue", Width = 250 };

        public string Column { get { return Items[cmb.SelectedIndex][0]; } }
        public string Value { get { return txt.Text.Trim(); } }

        /// <param name="values">項目ごとの、入力欄に最初に出す値（Items と同じ順）</param>
        public SameValueDialog(int rows, string column, string[] values)
        {
            Text = "まとめて同じ値にする";
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = MinimizeBox = false;
            StartPosition = FormStartPosition.CenterParent;
            ClientSize = new Size(470, 200);
            Font = SystemFonts.MessageBoxFont;

            Controls.Add(new Label
            {
                Location = new Point(14, 12), Size = new Size(442, 56),
                Text = "選んだ " + rows + " 行の1つの項目を、同じ値にします。\r\n" +
                       "点番号と点名は、空欄にすると空になります。",
            });
            Controls.Add(new Label { Text = "項目:", Location = new Point(14, 78), AutoSize = true });
            cmb.Location = new Point(110, 74);
            foreach (string[] it in Items) cmb.Items.Add(it[1]);
            int at = Array.FindIndex(Items, it => it[0] == column);
            cmb.SelectedIndex = at < 0 ? 1 : at;
            Controls.Add(new Label { Text = "値:", Location = new Point(14, 112), AutoSize = true });
            txt.Location = new Point(110, 108);
            txt.Text = values[cmb.SelectedIndex];
            // 項目を変えたら、まだ打ち直していないときだけ、その項目の値に入れ替える
            int shown = cmb.SelectedIndex;
            cmb.SelectedIndexChanged += (s, e) =>
            {
                if (txt.Text == values[shown]) txt.Text = values[cmb.SelectedIndex];
                shown = cmb.SelectedIndex;
            };
            Controls.Add(cmb); Controls.Add(txt);
            var ok = new Button { Text = "同じ値にする", Name = "btnSameOk", Location = new Point(240, 156), Size = new Size(118, 30), DialogResult = DialogResult.OK };
            var cancel = new Button { Text = "キャンセル", Name = "btnSameCancel", Location = new Point(368, 156), Size = new Size(88, 30), DialogResult = DialogResult.Cancel };
            Controls.Add(ok); Controls.Add(cancel);
            AcceptButton = ok; CancelButton = cancel;
            Shown += (s, e) => { txt.Focus(); txt.SelectAll(); };
            FormClosing += (s, e) =>
            {
                if (DialogResult != DialogResult.OK) return;
                if ((Column == "x" || Column == "y") && !Regex.IsMatch(Value, @"^-?\d+\.\d+$"))
                {
                    MessageBox.Show(this, "「" + Value + "」は座標として読めません。-6787.59 のように小数点つきの数で入力してください。", Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    txt.Focus();
                    e.Cancel = true;
                }
            };
        }
    }
}
