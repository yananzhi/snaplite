using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using LightSnap.Ocr;

class OcrTests
{
    static void Check(bool value, string message)
    {
        if (!value) throw new Exception(message);
    }

    // Child process for fault injection. Read an actual image request before
    // misbehaving, so the test goes through the same pipes as a real adapter.
    static int Fault(string mode)
    {
        int id;
        Wire.ReadImage(Console.OpenStandardInput(), out id);
        using (var output = Console.OpenStandardOutput())
        {
            if (mode == "crash") return 12;
            if (mode == "OOM" || mode == "TRUNCATED")
            {
                Wire.Error(output, id, mode);
                return 0;
            }
            if (mode == "header")
            {
                output.Write(BitConverter.GetBytes(16385), 0, 4);
                return 0;
            }
            if (mode == "payload")
            {
                var header = new {v=1, id, kind="text", format="utf8", payloadBytes=2097153};
                var bytes = Encoding.UTF8.GetBytes(new JavaScriptSerializer().Serialize(header));
                output.Write(BitConverter.GetBytes(bytes.Length), 0, 4);
                output.Write(bytes, 0, bytes.Length);
                return 0;
            }
            using (var packet = new MemoryStream())
            {
                Wire.Text(packet, mode == "stale" ? id - 1 : id, "rejected response");
                var bytes = packet.ToArray();
                if (mode == "utf8") bytes[bytes.Length - 1] = 255;
                output.Write(bytes, 0, mode == "partial" ? bytes.Length - 1 : bytes.Length);
                return mode == "EXIT" ? 13 : 0;
            }
        }
    }

    static void CheckFaults(string exe, byte[] png)
    {
        using (var limit = new CancellationTokenSource(15000))
        {
            var local = new Provider {id="faults", mode="local", executable=exe};
            foreach (var mode in new[]{"partial", "header", "payload", "utf8", "stale",
                                      "crash", "EXIT", "OOM", "TRUNCATED"})
            {
                local.Arguments = "--fault " + mode;
                try
                {
                    Worker.Run(local, png, 7, false, limit.Token);
                    throw new Exception("Unexpectedly accepted " + mode);
                }
                catch (EndOfStreamException) { Check(mode=="partial" || mode=="crash", mode); }
                catch (InvalidDataException) { Check(mode=="header" || mode=="payload" || mode=="stale", mode); }
                catch (DecoderFallbackException) { Check(mode=="utf8", mode); }
                catch (WorkerError ex) { Check(ex.Code == mode, mode); }
                Check(!limit.IsCancellationRequested, "hung on malformed response");
                Console.WriteLine("Rejected subprocess response: " + mode);
            }
            local.Arguments = "";
            Check(Worker.Run(local, png, 8, false, limit.Token).Text == "local", "failed recovery");
        }
    }

    static void CheckConfiguration()
    {
        string dir = Directory.CreateDirectory(Path.Combine(Path.GetTempPath(),
            "LightSnap-" + Guid.NewGuid().ToString("N"))).FullName;
        string file = Path.Combine(dir, "ocr-providers.json");
        string settings = Path.Combine(dir, "ocr.portable.json");
        string broker = Path.Combine(dir, "SnapLite.exe");
        try
        {
            File.WriteAllText(settings, "{}");
            var preferences = Preferences.ForBroker(broker);
            Check(preferences.selected == "windows-2x", "default to magnifying small text");
            Check(preferences.keepLines && !preferences.ShouldCopy && preferences.showPanel &&
                  preferences.language == "", "default result options");
            Check(preferences.FormatText("a\nb\r\nc\rd") == "a\r\nb\r\nc\r\nd", "preserve lines");
            var defaults = Provider.Load(broker);
            Check(defaults.Count == 3 && defaults.Single(p => p.id == preferences.selected).CanAutoRun,
                  "expected only Windows original, Windows 2x, and off");
            foreach (var legacy in new[] { "windows", "windows-2x", "xiaomi", "xiaomi-raw", "xiaomi-cpu", "off", "example" })
            {
                File.WriteAllText(settings, new JavaScriptSerializer().Serialize(new { selected = legacy, timeoutSeconds = 37 }));
                var restored = Preferences.ForBroker(broker);
                string expected = legacy == "off" || legacy == "example" ? legacy : "windows-2x";
                Check(restored.selected == expected && restored.timeoutSeconds == 37, "upgrade: " + legacy);
            }
            File.WriteAllText(settings, @"{""version"":2,""selected"":""windows"",""keepLines"":false,
                ""language"":""zh-Hans"",""theme"":2,""showPanel"":false}");
            preferences = Preferences.ForBroker(broker);
            Check(preferences.selected == "windows" && preferences.language == "zh-Hans" && preferences.theme == 2,
                  "explicit original size and language");
            Check(preferences.ShouldCopy && !preferences.showPanel, "hidden results must be copied");
            Check(preferences.FormatText(" 测试\r\n 文字，\r第 1\n\nline\nbreak\n.") == "测试文字，第 1 line break.",
                  "unwrap lines without spaces in Chinese");
            File.WriteAllText(settings, @"{""selected"":""off"",""autoCopy"":true}");
            preferences = Preferences.ForBroker(broker);
            Check(preferences.selected == "off" && preferences.showPanel && preferences.ShouldCopy,
                  "disable and independent copy preference");
            var json = @"[{""id"":""example"",""mode"":""online"",""name"":""Test"",
                ""executable"":""C:\\Test\\Adapter.exe"",""endpoint"":""https://example.invalid/api""}]";
            File.WriteAllText(file, json);
            var entry = Provider.Load(broker).Single(p => p.id == "example");
            Check(!entry.CanAutoRun && entry.mode == "online", "no automatic upload");
            File.WriteAllText(file, @"[{""id"":""local"",""mode"":""local"",""name"":""Test"",
                ""executable"":""C:\\Test\\Adapter.exe""}]");
            Check(!Provider.Load(broker).Single(p => p.id == "local").CanAutoRun, "local adapter needs user action");
            File.WriteAllText(file, json.Replace("https:", "http:"));
            try { Provider.Load(broker); throw new Exception("Insecure endpoint"); }
            catch (InvalidDataException) { }
            var local = Provider.Load(broker, false);
            Check(local.Any(p=>p.id=="windows") && !local.Any(p=>p.mode=="online"), "recovery list");
        }
        finally
        {
            File.Delete(file);
            File.Delete(settings);
            Directory.Delete(dir);
        }
    }

    static int Main(string[] args)
    {
        if (args.Length == 2 && args[0] == "--fault") return Fault(args[1]);
        if (args.Length == 1 && args[0] == "--hang")
        {
            Thread.Sleep(15000);
            return 1;
        }
        if (args.Length == 0)
        {
            int request;
            Wire.ReadImage(Console.OpenStandardInput(), out request);
            Wire.Text(Console.OpenStandardOutput(), request,
                      Environment.GetEnvironmentVariable("LIGHTSNAP_OCR_ENDPOINT") ?? "local");
            return 0;
        }
        CheckConfiguration();
        var exe = Process.GetCurrentProcess().MainModule.FileName;
        var png = SampleImage();
        CheckFaults(exe, png);
        var adapter = new Provider {id="mock", mode="online", executable=exe, endpoint="https://example.invalid/"};
        using (var guard = new CancellationTokenSource(30000))
        {
            try { Worker.Run(adapter, png, 1, false, guard.Token); throw new Exception("Missing consent"); }
            catch (InvalidOperationException) { }
            Check(Worker.Run(adapter, png, 2, true, guard.Token).Text == adapter.endpoint, "endpoint");
            try { Worker.Run(adapter, png, 3, false, guard.Token); throw new Exception("Consent carried over"); }
            catch (InvalidOperationException) { }
            adapter.mode = "local";
            Check(Worker.Run(adapter, png, 3, false, guard.Token).Text == "local", "local");
            adapter.Arguments = "--hang";
            using (var cancel = new CancellationTokenSource(200))
            {
                var elapsed = Stopwatch.StartNew();
                try { Worker.Run(adapter, png, 4, false, cancel.Token); throw new Exception("No cancellation"); }
                catch (IOException) { }
                catch (OperationCanceledException) { }
                Check(cancel.IsCancellationRequested && elapsed.ElapsedMilliseconds < 3000, "cancel");
            }
            var providers = Provider.Load(args[0], false);
            try { Worker.Run(providers.Single(p => p.id == "off"), png, 5, true, guard.Token); throw new Exception("Off started OCR"); }
            catch (InvalidOperationException) { }
            var windows = providers.Single(p => p.id == "windows");
            var zoom = providers.Single(p => p.id == "windows-2x");
            try
            {
                Worker.Run(windows, png, 11, false, guard.Token, "invalid_language");
                throw new Exception("Invalid language silently ignored");
            }
            catch (WorkerError e) { if (e.Code != "LANGUAGE") throw; }
            try
            {
                string text = Worker.Run(windows, png, 5, false, guard.Token).Text;
                Check(!string.IsNullOrWhiteSpace(text), "empty result");
                var blank = BlankImage(480, 120);
                Check(Worker.Run(windows, blank, 6, false, guard.Token).Text == "", "false positive");
                var doubled = Worker.Run(zoom, png, 7, false, guard.Token);
                Check(!doubled.ScaleFallback && !string.IsNullOrWhiteSpace(doubled.Text), "empty 2x result");
                Check(Worker.Run(zoom, blank, 8, false, guard.Token).Text == "", "2x false positive");
                var original = Worker.Run(zoom, BlankImage(4000, 3001), 9, false, guard.Token);
                Check(original.ScaleFallback && original.Text == "", "large image should fall back to original");
                try
                {
                    Worker.Run(zoom, BlankImage(4000, 12001), 10, false, guard.Token);
                    throw new Exception("Oversized original accepted");
                }
                catch (WorkerError e) { if (e.Code != "DIMENSIONS") throw; }
            }
            catch (WorkerError e)
            {
                if (e.Code != "LANGUAGE") throw;
                Console.WriteLine("No Windows OCR language installed; engine correctly rejected request.");
            }
        }
        Console.WriteLine("OCR framing, adapters, cancellation and Windows worker checked.");
        return 0;
    }

    // Exercise the actual Windows engine without a screenshot, sample files or
    // an external image library. Exact glyphs depend on the installed languages.
    static byte[] SampleImage()
    {
        using (var image = new Bitmap(480, 120))
        using (var graphics = Graphics.FromImage(image))
        using (var font = new Font("Segoe UI", 36, GraphicsUnit.Pixel))
        using (var source = new MemoryStream())
        {
            graphics.Clear(Color.White);
            graphics.DrawString("0123456789", font, Brushes.Black, 20, 8);
            graphics.DrawString("SnapLite Windows OCR", font, Brushes.Black, 20, 60);
            image.Save(source, System.Drawing.Imaging.ImageFormat.Png);
            return source.ToArray();
        }
    }

    static byte[] BlankImage(int width, int height)
    {
        using (var image = new Bitmap(width, height, System.Drawing.Imaging.PixelFormat.Format1bppIndexed))
        using (var source = new MemoryStream())
        {
            image.Save(source, System.Drawing.Imaging.ImageFormat.Png);
            return source.ToArray();
        }
    }
}
