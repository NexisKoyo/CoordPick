// 項目名の対応を確認する画面。初めて見る見出しについて、どの列が点番号・点名・X・Yかを決めてもらう。
// 決めた内容は記憶し、同じ見出しの資料では次から聞かない。
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using System.Windows.Forms;

namespace CoordPick
{
    internal sealed class ProfileDialog : Form
    {
        private readonly Dictionary<string, object> profile;
        private readonly DataGridView grid = new DataGridView();
        private readonly TextBox nullNames = new TextBox();
        private readonly CheckBox useNum = new CheckBox { Name = "chkUseNum", Text = "数値を専用の認識器で読む（かすれた印字の帳票向け。学習の対象にもなる）", AutoSize = true };

        /// <param name="profile">プロファイル（確定するとこの中身を書き換える）</param>
        /// <param name="sample">この見出しの表の例（なければ null）</param>
        /// <param name="crop">その表の先頭部分の画像（なければ null）</param>
        /// <param name="excludable">この見出しの表のうち、まだ除外していないものの数（0なら除外ボタンを出さない）</param>
        /// <param name="where">表のある場所の説明（例: p7 ブロック1 ほか2件）</param>
        public ProfileDialog(Dictionary<string, object> profile, BlockInfo sample, Bitmap crop, int excludable = 0, string where = "")
        {
            this.profile = profile;
            Text = "項目名の対応の確認 - " + Json.S(profile, "id");
            Font = new Font("Yu Gothic UI", 9f);
            StartPosition = FormStartPosition.CenterParent;
            ClientSize = new Size(900, 640);
            MinimizeBox = false;
            ShowInTaskbar = false;

            var info = new Label
            {
                Dock = DockStyle.Top, Height = 70, Padding = new Padding(8, 8, 8, 0),
                Text = "この見出しの表は初めてです。各項目が何にあたるかを選んでください。\r\n「確認して記憶」を押すと、同じ見出しの表には次から自動で当てはめます。" +
                       (excludable > 1 ? "\r\n要らない表なら「このブロックを除外」（上の画像の表だけを除外し、同じ見出しの次の表を表示）か「この見出しの表をすべて除外」を押してください（" + where + "）。"
                        : excludable > 0 ? "\r\n座標の表ではない、または要らない表なら「このブロックを除外」を押してください（" + where + "）。" : ""),
            };
            var pic = new PictureBox { Dock = DockStyle.Top, Height = crop == null ? 0 : 230, SizeMode = PictureBoxSizeMode.Zoom, Image = crop, BackColor = Color.White, BorderStyle = BorderStyle.FixedSingle };

            grid.Dock = DockStyle.Fill;
            grid.AllowUserToAddRows = false;
            grid.AllowUserToDeleteRows = false;
            grid.AllowUserToResizeRows = false;
            grid.RowHeadersVisible = false;
            grid.EditMode = DataGridViewEditMode.EditOnEnter;
            grid.AutoSizeColumnsMode = DataGridViewAutoSizeColumnsMode.Fill;
            grid.Columns.Add(new DataGridViewTextBoxColumn { Name = "header", HeaderText = "資料の見出し", ReadOnly = true, FillWeight = 30 });
            var combo = new DataGridViewComboBoxColumn { Name = "role", HeaderText = "意味", FillWeight = 20, FlatStyle = FlatStyle.Flat };
            combo.Items.AddRange(Labels.RoleNames);
            grid.Columns.Add(combo);
            grid.Columns.Add(new DataGridViewTextBoxColumn { Name = "sample", HeaderText = "読み取った値の例", ReadOnly = true, FillWeight = 50 });

            List<string> sig = Json.SL(Json.Get(profile, "header_signature")), roles = Json.SL(Json.Get(profile, "roles"));
            bool aligned = sample != null && sample.Headers.Count == sig.Count;
            for (int i = 0; i < sig.Count; i++)
            {
                string ex = aligned ? string.Join("   ", sample.Rows.Take(4).Select(r => r[i]).Where(s => s != "")) : "";
                grid.Rows.Add(sig[i] == "" ? "（見出しなし）" : sig[i], Labels.Role(i < roles.Count ? roles[i] : "IGNORE"), ex);
            }

            var bottom = new Panel { Size = new Size(900, 110), Dock = DockStyle.Bottom };   // ボタンを右寄せにするので、先に幅を決める
            var lbl = new Label { Text = "空欄として扱う点名（カンマ区切り）。この点名のときは点番号を点名にします:", Location = new Point(8, 8), AutoSize = true };
            nullNames.Location = new Point(10, 30);
            nullNames.Width = 320;
            nullNames.Text = string.Join(",", Json.SL(Json.Get(profile, "null_names")));
            useNum.Location = new Point(10, 60);
            useNum.Checked = Json.S(profile, "recognizer") != "";
            var ok = new Button { Text = "確認して記憶", Size = new Size(130, 30), Anchor = AnchorStyles.Right | AnchorStyles.Bottom, Location = new Point(900 - 280, 70) };
            var cancel = new Button { Text = "あとで", Size = new Size(110, 30), Anchor = AnchorStyles.Right | AnchorStyles.Bottom, Location = new Point(900 - 130, 70), DialogResult = DialogResult.Cancel };
            ok.Click += (s, e) => Accept();
            bottom.Controls.AddRange(new Control[] { lbl, nullNames, useNum, ok, cancel });
            if (excludable > 0)
            {
                // 除外は Abort で返す（呼び出し側がブロックを除外する。項目名の対応は記憶しない）
                var ex = new Button { Name = "btnExcludeBlocks", Text = excludable > 1 ? "この見出しの表をすべて除外（" + excludable + "）" : "このブロックを除外", Size = new Size(excludable > 1 ? 230 : 150, 30),
                                      Anchor = AnchorStyles.Right | AnchorStyles.Bottom, DialogResult = DialogResult.Abort };
                ex.Location = new Point(900 - 290 - ex.Width, 70);
                bottom.Controls.Add(ex);
                if (excludable > 1)
                {
                    // 表示している表だけを除外は Retry で返す（呼び出し側が、同じ見出しの次の表でもう一度この画面を出す）
                    var one = new Button { Name = "btnExcludeThis", Text = "このブロックを除外", Size = new Size(150, 30),
                                           Anchor = AnchorStyles.Right | AnchorStyles.Bottom, DialogResult = DialogResult.Retry };
                    // 並びは左から「すべて除外」「このブロックを除外」「確認して記憶」「あとで」
                    one.Location = new Point(900 - 290 - one.Width, 70);
                    ex.Location = new Point(one.Left - 10 - ex.Width, 70);
                    bottom.Controls.Add(one);
                }
            }

            Controls.Add(grid);
            Controls.Add(pic);
            Controls.Add(info);
            Controls.Add(bottom);
            AcceptButton = ok;
            CancelButton = cancel;
        }

        private void Accept()
        {
            grid.EndEdit();
            var roles = new List<string>();
            foreach (DataGridViewRow r in grid.Rows)
            {
                int i = Array.IndexOf(Labels.RoleNames, r.Cells["role"].Value as string);
                roles.Add(i < 0 ? "IGNORE" : Labels.Roles[i]);
            }
            foreach (string need in new[] { "X", "Y" })
                if (roles.Count(x => x == need) != 1)
                {
                    MessageBox.Show(this, need + " にあたる項目をちょうど1つ選んでください。", Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    return;
                }
            foreach (string once in new[] { "NO", "NAME" })
                if (roles.Count(x => x == once) > 1)
                {
                    MessageBox.Show(this, Labels.Role(once) + " にあたる項目は1つまでです。", Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    return;
                }
            if (!roles.Contains("NO") && !roles.Contains("NAME") &&
                MessageBox.Show(this, "点番号も点名も選ばれていません。X列の左の列から自動で探します。よろしいですか？", Text, MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK)
                return;
            profile["roles"] = roles.Cast<object>().ToArray();
            profile["null_names"] = nullNames.Text.Split(',').Select(s => s.Trim()).Where(s => s != "").Cast<object>().ToArray();
            if (useNum.Checked) profile["recognizer"] = ModelStore.Id; else profile.Remove("recognizer");
            profile["confirmed"] = true;
            DialogResult = DialogResult.OK;
        }
    }
}
