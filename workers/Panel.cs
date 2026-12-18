using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;
using Microsoft.Win32;

namespace LightSnap.Ocr
{
    sealed class Panel : Form
    {
        [DllImport("kernel32.dll")] static extern IntPtr MapViewOfFile(IntPtr map, uint access,
            uint high, uint low, UIntPtr size);
        [DllImport("kernel32.dll")] static extern bool UnmapViewOfFile(IntPtr view);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
        [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr hwnd, int key, ref int value, int size);
        [DllImport("uxtheme.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
        static extern int SetWindowTheme(IntPtr hwnd, string app, string classes);

        // Snap's native entry point initializes STA and DPI awareness.
        static int Main()
        {
            try
            {
                string[] args = Environment.GetCommandLineArgs();
                if (args.Length == 2 && (args[1] == "--windows" || args[1] == "--windows-2x"))
                    return Task.Run(() => WindowsWorker.Run(args[1] == "--windows-2x")).GetAwaiter().GetResult();
                long raw;
                int size;
                if (args.Length != 4 || args[1] != "--panel" ||
                    !long.TryParse(args[2], out raw) || !int.TryParse(args[3], out size) ||
                    size < 1 || size > Wire.MaxPng) return 2;
                IntPtr handle = new IntPtr(raw);
                IntPtr view = MapViewOfFile(handle, 4, 0, 0, new UIntPtr((uint)size));
                if (view == IntPtr.Zero) return 2;
                byte[] png = new byte[size];
                Marshal.Copy(view, png, 0, size);
                UnmapViewOfFile(view);
                CloseHandle(handle);
                Application.EnableVisualStyles();
                using (var panel = new Panel(png))
                {
                    // Run the message loop without showing a window until we know
                    // whether the result needs review, cancellation or recovery.
                    panel.CreateHandle();
                    panel.FormClosed += (s, e) => Application.ExitThread();
                    panel.BeginInvoke(new Action(panel.Initialize));
                    Application.Run();
                    return panel.finished ? 10 : 0;
                }
            }
            catch { return 1; }
        }

        readonly byte[] png;
        readonly Preferences preference;
        readonly Provider provider;
        CancellationTokenSource active;
        int request;
        bool cancelled, finished;

        readonly Label status = new Label { AutoEllipsis=true, TextAlign=ContentAlignment.MiddleLeft };
        readonly Label count = new Label { TextAlign=ContentAlignment.MiddleLeft };
        readonly TextBox output = new TextBox { Multiline=true, ScrollBars=ScrollBars.Vertical,
            AcceptsReturn=true, HideSelection=false, BorderStyle=BorderStyle.None,
            MaxLength=4*1024*1024, AccessibleName="识别结果" };
        readonly Button run, part, all, done;
        readonly Color line, muted, error;
        static readonly Color accent = Color.FromArgb(37, 99, 235);

        Panel(byte[] png)
        {
            this.png = png;
            string exe = Application.ExecutablePath;
            try
            {
                preference = Preferences.ForBroker(exe);
                bool external = preference.selected != "windows-2x" &&
                    preference.selected != "windows" && preference.selected != "off";
                provider = Provider.Load(exe, external).Find(p => p.id == preference.selected);
            }
            catch { preference = new Preferences(); }

            bool dark = preference.theme == 2 || (preference.theme == 0 && Equals(Registry.GetValue(
                @"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize",
                "AppsUseLightTheme", 1), 0));
            BackColor = dark ? Color.FromArgb(23, 28, 38) : Color.FromArgb(245, 247, 251);
            ForeColor = dark ? Color.FromArgb(240, 244, 251) : Color.FromArgb(23, 32, 51);
            line = dark ? Color.FromArgb(66, 78, 97) : Color.FromArgb(214, 222, 234);
            muted = dark ? Color.FromArgb(175, 189, 210) : Color.FromArgb(83, 99, 123);
            error = dark ? Color.FromArgb(255, 177, 150) : Color.FromArgb(171, 58, 31);
            output.BackColor = dark ? Color.FromArgb(33, 41, 55) : Color.White;
            output.ForeColor = ForeColor;
            count.ForeColor = status.ForeColor = muted;
            DoubleBuffered = ResizeRedraw = true;
            SuspendLayout();
            Text = "SnapLite · 提取文字";
            Font = new Font("Microsoft YaHei UI", 10);
            AutoScaleDimensions = new SizeF(96, 96);
            AutoScaleMode = AutoScaleMode.Dpi;
            StartPosition = FormStartPosition.CenterScreen;
            TopMost = true;
            ShowIcon = false;
            ClientSize = new Size(560, 404);
            MinimumSize = new Size(500, 320);

            var heading = new Label { Text="识别结果", Font=new Font(Font.FontFamily, 14, FontStyle.Bold),
                TextAlign=ContentAlignment.MiddleLeft };
            var source = new Label { Text=provider == null ? "识别服务不可用" : provider.ToString(),
                ForeColor=muted, AutoEllipsis=true, UseMnemonic=false, TextAlign=ContentAlignment.MiddleLeft };
            run = new ActionButton(this, "开始识别");
            part = new ActionButton(this, "复制选中");
            all = new ActionButton(this, "复制全部");
            done = new ActionButton(this, "完成");
            var right = AnchorStyles.Right;
            var bottom = AnchorStyles.Bottom;
            heading.SetBounds(20, 12, 268, 30);
            source.SetBounds(20, 42, 400, 24);
            source.Anchor |= right;
            run.SetBounds(438, 22, 102, 34);
            run.Anchor = AnchorStyles.Top | right;
            output.SetBounds(36, 94, 488, 196);
            output.Font = new Font(Font.FontFamily, 11);
            output.Anchor |= right | bottom;
            status.SetBounds(20, 312, 520, 28);
            status.Anchor = bottom | AnchorStyles.Left | right;
            count.SetBounds(20, 350, 200, 36);
            count.Anchor = bottom | AnchorStyles.Left | right;
            part.SetBounds(226, 350, 104, 36);
            all.SetBounds(340, 350, 104, 36);
            done.SetBounds(454, 350, 86, 36);
            part.Anchor = all.Anchor = done.Anchor = bottom | right;
            Controls.AddRange(new Control[] { heading, source, output, status, count, part, all, done, run });
            output.TextChanged += (s, e) => UpdateActions();
            output.MouseUp += (s, e) => UpdateSelection();
            output.KeyUp += (s, e) => UpdateSelection();
            output.GotFocus += (s, e) => Invalidate();
            output.LostFocus += (s, e) => { UpdateSelection(); Invalidate(); };
            all.Click += (s, e) => Copy(output.Text);
            part.Click += (s, e) => Copy(output.SelectedText);
            done.Click += (s, e) => Complete();
            run.Click += (s, e) => Recognize();
            FormClosing += (s, e) => { if (active != null) active.Cancel(); };
            if (dark)
            {
                HandleCreated += (s, e) => {
                    int on = 1;
                    DwmSetWindowAttribute(Handle, 20, ref on, sizeof(int));
                };
                output.HandleCreated += (s, e) => SetWindowTheme(output.Handle, "DarkMode_Explorer", null);
            }
            ResumeLayout();
        }

        static void Surface(Graphics g, Rectangle area, int radius, Color fill, Color outline)
        {
            int d = Math.Max(2, Math.Min(radius * 2, Math.Min(area.Width, area.Height) - 1));
            using (var path = new GraphicsPath())
            using (var brush = new SolidBrush(fill))
            using (var pen = new Pen(outline))
            {
                path.AddArc(area.Left, area.Top, d, d, 180, 90);
                path.AddArc(area.Right - d - 1, area.Top, d, d, 270, 90);
                path.AddArc(area.Right - d - 1, area.Bottom - d - 1, d, d, 0, 90);
                path.AddArc(area.Left, area.Bottom - d - 1, d, d, 90, 90);
                path.CloseFigure();
                g.SmoothingMode = SmoothingMode.AntiAlias;
                g.FillPath(brush, path);
                g.DrawPath(pen, path);
            }
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            int padding = output.Left - count.Left;
            Surface(e.Graphics, Rectangle.Inflate(output.Bounds, padding, padding), padding * 3 / 4,
                output.BackColor, output.Focused ? accent : line);
        }

        sealed class ActionButton : Button
        {
            readonly Panel parent;
            bool hot;

            public ActionButton(Panel parent, string caption)
            {
                this.parent = parent;
                Text = caption;
                FlatStyle = FlatStyle.Flat;
                Cursor = Cursors.Hand;
                MouseEnter += (s, e) => { hot = true; Invalidate(); };
                MouseLeave += (s, e) => { hot = false; Invalidate(); };
            }

            protected override void OnPaint(PaintEventArgs e)
            {
                bool primary = Enabled && (this == parent.all ||
                    (this == parent.run && parent.output.TextLength == 0 && parent.active == null));
                Color fill = primary ? accent : parent.output.BackColor;
                Color ink = !Enabled ? parent.muted : primary ? Color.White : parent.ForeColor;
                if (Enabled && hot) fill = primary ? Color.FromArgb(29, 78, 216) : parent.BackColor;
                Surface(e.Graphics, ClientRectangle, Height / 4, fill,
                    primary || (hot && Enabled) ? accent : parent.line);
                TextRenderer.DrawText(e.Graphics, Text, Font, ClientRectangle, ink,
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                if (Focused && ShowFocusCues)
                    ControlPaint.DrawFocusRectangle(e.Graphics, Rectangle.Inflate(ClientRectangle, -4, -4), ink, fill);
            }
        }

        protected override bool ProcessCmdKey(ref Message msg, Keys key)
        {
            if (key == Keys.Escape)
            {
                if (active != null) Recognize();
                else Close();
                return true;
            }
            if (key == (Keys.Control | Keys.A) && output.Focused)
            {
                output.SelectAll();
                UpdateSelection();
                return true;
            }
            return base.ProcessCmdKey(ref msg, key);
        }

        void Complete()
        {
            finished = true;
            Close();
        }

        void UpdateActions()
        {
            int n = 0;
            foreach (char c in output.Text)
                if (c != '\r' && c != '\n' && !char.IsLowSurrogate(c)) n++;
            count.Text = n.ToString("N0") + " 个字符";
            all.Enabled = active == null && n != 0;
            done.Enabled = active == null;
            UpdateSelection();
        }

        void UpdateSelection()
        {
            part.Enabled = all.Enabled && output.SelectionLength > 0;
        }

        void Status(string text, bool warning = false)
        {
            status.ForeColor = warning ? error : muted;
            status.Text = text;
        }

        bool Copy(string text)
        {
            if (text.Length == 0) { Status("请先选择需要复制的文字。"); return false; }
            try { Clipboard.SetText(text); Status("已复制到剪贴板。"); return true; }
            catch (ExternalException) { Status("剪贴板正忙，请重试。", true); return false; }
        }

        void Initialize()
        {
            run.Enabled = provider != null && provider.id != "off";
            output.ReadOnly = !run.Enabled;
            UpdateActions();
            if (provider == null) Status("识别服务不可用，请在设置中检查服务配置。", true);
            else if (!run.Enabled) Status("文字识别已关闭。请在设置中启用。");
            else if (provider.mode == "online") Status("联网服务 · 提交前将确认目标地址。");
            else if (!provider.CanAutoRun) Status("本地服务 · 只读取未标注的选区。");
            if (preference.showPanel || provider == null || !provider.CanAutoRun) Show();
            if (provider != null && provider.CanAutoRun) Recognize();
        }

        async void Recognize()
        {
            if (active != null) { cancelled = true; active.Cancel(); return; }
            bool online = provider.mode == "online";
            if (online && MessageBox.Show(this, "本次将把原始选区交给下列程序并上传至\n" +
                provider.endpoint + "\n\n" + provider.executable + "\n\n是否同意本次上传？",
                "确认联网识别", MessageBoxButtons.YesNo, MessageBoxIcon.Question,
                MessageBoxDefaultButton.Button2) != DialogResult.Yes) return;

            cancelled = false;
            int id = ++request;
            using (var progress = new System.Windows.Forms.Timer { Interval = 1500 })
            using (var cancel = new CancellationTokenSource(TimeSpan.FromSeconds(preference.timeoutSeconds)))
            {
                active = cancel;
                output.ReadOnly = true;
                run.Text = "取消识别";
                UpdateActions();
                Status("正在识别，按 Esc 可取消…");
                var elapsed = System.Diagnostics.Stopwatch.StartNew();
                progress.Tick += (s, e) => {
                    if (IsDisposed || cancel.IsCancellationRequested) return;
                    if (!Visible) Show();
                    progress.Interval = 1000;
                    Status("已等待 " + (int)elapsed.Elapsed.TotalSeconds + " 秒，超时上限 " +
                        preference.timeoutSeconds + " 秒。按 Esc 可取消。");
                };
                progress.Start();
                try
                {
                    var result = await Task.Run(() => Worker.Run(provider, png, id, online, cancel.Token,
                                                                  preference.language));
                    cancel.Token.ThrowIfCancellationRequested();
                    if (IsDisposed) return;
                    output.Text = preference.FormatText(result.Text);
                    if (string.IsNullOrWhiteSpace(output.Text)) Status("未识别到文字。");
                    else
                    {
                        Status("可直接编辑识别结果。按 Esc 返回截图。");
                        if (preference.ShouldCopy && Copy(output.Text) && !preference.showPanel)
                        {
                            Complete();
                            return;
                        }
                        if (result.ScaleFallback) status.Text = "选区过大，已用原图识别。" + status.Text;
                    }
                }
                catch (Exception ex)
                {
                    if (IsDisposed) return;
                    var expected = ex as WorkerError;
                    Status(cancel.IsCancellationRequested ?
                        (cancelled ? "已取消识别。" : "识别超时，请缩小选区或调整超时时间。") :
                        Explain(expected == null ? "" : expected.Code), !cancelled);
                }
                finally
                {
                    active = null;
                    if (!IsDisposed && !finished)
                    {
                        run.Text = "重新识别";
                        output.ReadOnly = false;
                        UpdateActions();
                        if (!Visible) Show();
                        output.Focus();
                    }
                }
            }
        }

        static string Explain(string code)
        {
            switch (code)
            {
                case "LANGUAGE": return "请先在 Windows 语言设置中安装所选语言的文字识别功能。";
                case "DIMENSIONS": return "图片尺寸超出引擎限制，请缩小选区。";
                case "MISSING": return "未找到识别程序，请检查服务配置。";
                case "TRUNCATED": return "输出已截断，请缩小选区重试。";
                default: return "识别失败或服务响应无效，请重试或在设置中切换服务。";
            }
        }
    }
}
