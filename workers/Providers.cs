using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using Microsoft.Win32;

namespace LightSnap.Ocr
{
    sealed class Provider
    {
        public string id { get; set; }
        public string name { get; set; }
        public string mode { get; set; }
        public string executable { get; set; }
        public string endpoint { get; set; }
        internal string Arguments = "";
        public override string ToString()
        {
            return mode == "online" ? name + "（联网）" : name;
        }

        public static List<Provider> Load(string broker, bool external = true)
        {
            string root = Path.GetDirectoryName(broker);
            var providers = new List<Provider> {
                new Provider {id="windows-2x", name="Windows 小字放大 2×", mode="local",
                              executable=broker, Arguments="--windows-2x"},
                new Provider {id="windows", name="Windows 原图识别", mode="local",
                              executable=broker, Arguments="--windows"},
                new Provider {id="off", name="关闭文字识别"}
            };
            string file = Path.Combine(root, "ocr-providers.json");
            if (!external || !File.Exists(file)) return providers;
            var extra = new JavaScriptSerializer { MaxJsonLength=65536, RecursionLimit=6 }
                .Deserialize<Provider[]>(ReadJson(file));
            foreach (var p in extra)
            {
                if (p == null || !Regex.IsMatch(p.id ?? "", @"\A[a-z0-9_-]{1,48}\z") ||
                    providers.Exists(q => q.id == p.id) ||
                    string.IsNullOrWhiteSpace(p.name) || p.name.Length > 48 ||
                    Regex.IsMatch(p.name, @"[\p{C}]") ||
                    !Regex.IsMatch(p.executable ?? "", @"\A[A-Za-z]:[\\/].+\.exe\z", RegexOptions.IgnoreCase))
                    throw new InvalidDataException();
                p.executable = Path.GetFullPath(p.executable);
                if (p.mode == "online")
                {
                    Uri url;
                    if (!Uri.TryCreate(p.endpoint, UriKind.Absolute, out url) ||
                        url.Scheme != Uri.UriSchemeHttps || url.UserInfo != "" || url.Fragment != "" ||
                        url.Query != "") throw new InvalidDataException();
                    p.endpoint = url.AbsoluteUri;
                }
                else if (p.mode != "local" || p.endpoint != null) throw new InvalidDataException();
                providers.Add(p);
            }
            return providers;
        }

        public static string ReadJson(string file)
        {
            if (new FileInfo(file).Length > 65536) throw new InvalidDataException();
            return File.ReadAllText(file);
        }

        // Never start an external adapter implicitly, even if it was last selected.
        public bool CanAutoRun { get { return (id == "windows" || id == "windows-2x") && mode == "local"; } }
    }

    sealed class Preferences
    {
        public int version { get; set; }
        public string selected { get; set; }
        public int timeoutSeconds { get; set; }
        public string language { get; set; }
        public bool keepLines { get; set; }
        public bool autoCopy { get; set; }
        public bool showPanel { get; set; }
        public int theme { get; set; }

        public Preferences()
        {
            selected = "windows-2x";
            language = "";
            keepLines = showPanel = true;
            timeoutSeconds = 60;
        }

        public static Preferences ForBroker(string broker)
        {
            // A portable installation is independent of the current account.
            string path = Path.Combine(Path.GetDirectoryName(broker), "ocr.portable.json");
            if (File.Exists(path)) return LoadPortable(path);
            var p = new Preferences();
            using (var settings = Registry.CurrentUser.OpenSubKey(@"Software\LightSnap"))
            {
                if (settings == null) return p;
                p.selected = settings.GetValue("OcrProvider") as string ?? p.selected;
                p.language = settings.GetValue("OcrLanguage") as string ?? "";
                p.autoCopy = Equals(settings.GetValue("OcrCopy"), 1);
                p.showPanel = !Equals(settings.GetValue("OcrPanel"), 0);
                p.keepLines = !Equals(settings.GetValue("OcrKeepLines"), 0);
                p.theme = settings.GetValue("Theme") as int? ?? 0;
            }
            return p;
        }

        static Preferences LoadPortable(string path)
        {
            var p = new JavaScriptSerializer().Deserialize<Preferences>(Provider.ReadJson(path));
            if (p == null || p.timeoutSeconds < 1 || p.timeoutSeconds > 600) throw new InvalidDataException();
            // Before v2, "windows" was the default. Keep explicit choices made since the change.
            if (p.version < 2 && (p.selected == "windows" ||
                (p.selected ?? "").StartsWith("xiaomi", StringComparison.Ordinal)))
                p.selected = "windows-2x";
            return p;
        }

        public bool ShouldCopy { get { return autoCopy || !showPanel; } }

        public string FormatText(string text)
        {
            text = text.Replace("\r\n", "\n").Replace('\r', '\n');
            if (keepLines) return text.Replace("\n", "\r\n");
            var result = new StringBuilder();
            foreach (string row in text.Split('\n'))
            {
                string line = row.Trim();
                if (line.Length == 0) continue;
                // Wrap Latin words with a space. Chinese and Japanese normally
                // join directly, including after full-width punctuation.
                if (result.Length > 0 && result[result.Length - 1] < 0x3000 && line[0] < 0x3000 &&
                    ".,!?;:)]}".IndexOf(line[0]) < 0) result.Append(' ');
                result.Append(line);
            }
            return result.ToString();
        }
    }

    sealed class Worker : IDisposable
    {
        [DllImport("kernel32.dll")] static extern IntPtr CreateJobObject(IntPtr attr, string name);
        [DllImport("kernel32.dll")] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
        [DllImport("kernel32.dll")] static extern bool TerminateJobObject(IntPtr job, uint exitCode);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

        readonly Process process;
        readonly IntPtr job;
        readonly System.Threading.Tasks.Task drain;

        Worker(Provider provider, string language)
        {
            if (!File.Exists(provider.executable)) throw new WorkerError("MISSING");
            var start = new ProcessStartInfo {
                FileName=provider.executable,
                Arguments=provider.Arguments,
                WorkingDirectory=Path.GetDirectoryName(provider.executable),
                CreateNoWindow=true, UseShellExecute=false,
                RedirectStandardInput=true, RedirectStandardOutput=true, RedirectStandardError=true
            };
            start.EnvironmentVariables.Remove("LIGHTSNAP_OCR_ENDPOINT");
            start.EnvironmentVariables.Remove("LIGHTSNAP_OCR_LANGUAGE");
            if (provider.CanAutoRun && !string.IsNullOrEmpty(language))
                start.EnvironmentVariables["LIGHTSNAP_OCR_LANGUAGE"] = language;
            if (provider.mode == "online")
                start.EnvironmentVariables["LIGHTSNAP_OCR_ENDPOINT"] = provider.endpoint;
            job = CreateJobObject(IntPtr.Zero, null);
            if (job == IntPtr.Zero) throw new WorkerError("START");
            process = new Process { StartInfo = start };
            try
            {
                process.Start();
                if (!AssignProcessToJobObject(job, process.Handle))
                {
                    if (!process.HasExited) process.Kill();
                    throw new WorkerError("START");
                }
                drain = process.StandardError.BaseStream.CopyToAsync(Stream.Null, 4096);
            }
            catch
            {
                Dispose();
                throw;
            }
        }

        public static Recognition Run(Provider provider, byte[] png, int id, bool consent,
                                      CancellationToken cancel, string language = "")
        {
            if (provider.id == "off" || (provider.mode != "local" && !consent))
                throw new InvalidOperationException();
            cancel.ThrowIfCancellationRequested();
            using (var worker = new Worker(provider, language))
            using (cancel.Register(() => TerminateJobObject(worker.job, 1)))
            {
                var child = worker.process;
                Wire.Image(child.StandardInput.BaseStream, id, png);
                child.StandardInput.Close();
                var result = Wire.ReadText(child.StandardOutput.BaseStream, id);
                child.WaitForExit();
                worker.drain.GetAwaiter().GetResult();
                cancel.ThrowIfCancellationRequested();
                if (child.ExitCode != 0) throw new WorkerError("EXIT");
                return result;
            }
        }

        public void Dispose()
        {
            TerminateJobObject(job, 1);
            CloseHandle(job);
            process.Dispose();
        }
    }
}
