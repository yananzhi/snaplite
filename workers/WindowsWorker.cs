using System;
using System.Collections.Generic;
using System.Threading;
using Windows.Foundation;
using Windows.Globalization;
using System.Linq;
using System.Text;
using Windows.Graphics.Imaging;
using Windows.Media.Ocr;
using Windows.Storage.Streams;

namespace LightSnap.Ocr
{
    static class WindowsWorker
    {
        static string FormatLine(OcrLine line)
        {
            // Windows inserts spaces between individual Chinese words.
            // Preserve gaps where the source actually contains whitespace.
            var text = new StringBuilder();
            OcrWord prev = null;
            foreach (var word in line.Words)
            {
                if (prev != null)
                {
                    var left = prev.BoundingRect;
                    var right = word.BoundingRect;
                    double gap = right.X - left.Right;
                    bool wideLeft = prev.Text.Any(c => c >= 0x3000);
                    bool wideRight = word.Text.Any(c => c >= 0x3000);
                    // Full-width punctuation often has a large blank side bearing.
                    double threshold = prev.Text.Any(c => c >= 0x3000 && char.IsPunctuation(c))
                        ? 0.85 : wideLeft && wideRight ? 0.4 : 0.3;
                    if ((!wideLeft && !wideRight) || gap >= threshold * Math.Max(left.Height, right.Height))
                        text.Append(' ');
                }
                text.Append(word.Text);
                prev = word;
            }
            return text.ToString();
        }

        // Compile against the Windows 11 inbox WinMetadata projections alone.
        static T Wait<T>(IAsyncOperation<T> op)
        {
            using (var done = new ManualResetEventSlim())
            {
                op.Completed = (operation, status) => done.Set();
                done.Wait();
                return op.GetResults();
            }
        }

        static Recognition Recognize(byte[] png, bool enlarge)
        {
            string tag = Environment.GetEnvironmentVariable("LIGHTSNAP_OCR_LANGUAGE");
            var engine = string.IsNullOrEmpty(tag) ? OcrEngine.TryCreateFromUserProfileLanguages() :
                Language.IsWellFormed(tag) ? OcrEngine.TryCreateFromLanguage(new Language(tag)) : null;
            if (engine == null) throw new WorkerError("LANGUAGE");
            using (var input = new InMemoryRandomAccessStream())
            {
                using (var writer = new DataWriter(input))
                {
                    writer.WriteBytes(png);
                    Wait<uint>(writer.StoreAsync());
                    writer.DetachStream();
                }
                input.Seek(0);
                var decoder = Wait(BitmapDecoder.CreateAsync(BitmapDecoder.PngDecoderId, input));
                uint w = decoder.PixelWidth, h = decoder.PixelHeight;
                uint limit = OcrEngine.MaxImageDimension;
                const ulong pixelBudget = 48000000;
                if (w > limit || (ulong)w * h > pixelBudget || limit < 256)
                    throw new WorkerError("DIMENSIONS");
                // Tall selections are read in strips. If doubling the width or
                // area would exceed the limits, use the original for this run.
                bool fallback = enlarge && (w > limit / 2 || (ulong)w * h > pixelBudget / 4);
                if (fallback) enlarge = false;
                if (enlarge)
                {
                    w *= 2;
                    h *= 2;
                }
                var lines = new List<string>();
                // Adjacent strips share 128 rows. Assign lines by their absolute centre.
                // Repeated content at different coordinates must not be deduplicated.
                uint step = Math.Min(2048, limit - 128);
                for (uint y = 0; y < h; y += step)
                {
                    uint top = y == 0 ? 0 : y - 64;
                    uint bottom = Math.Min(h, y + step + 64);
                    var transform = new BitmapTransform { Bounds = new BitmapBounds {
                        X = 0, Y = top, Width = w, Height = bottom - top
                    }};
                    if (enlarge)
                    {
                        // BitmapTransform crops in scaled coordinates. The strip
                        // offsets and overlap above are also in output pixels.
                        transform.ScaledWidth = w;
                        transform.ScaledHeight = h;
                        transform.InterpolationMode = BitmapInterpolationMode.Cubic;
                    }
                    using (var bmp = Wait(decoder.GetSoftwareBitmapAsync(BitmapPixelFormat.Bgra8,
                        BitmapAlphaMode.Ignore, transform, ExifOrientationMode.IgnoreExifOrientation,
                        ColorManagementMode.DoNotColorManage)))
                    {
                        var result = Wait(engine.RecognizeAsync(bmp));
                        foreach (var line in result.Lines)
                        {
                            if (line.Words.Count == 0) continue;
                            var centre = top + line.Words.Average(word =>
                                word.BoundingRect.Y + word.BoundingRect.Height / 2);
                            if (centre >= y && centre < y + step) lines.Add(FormatLine(line));
                        }
                    }
                }
                return new Recognition { Text = string.Join("\n", lines), ScaleFallback = fallback };
            }
        }

        public static int Run(bool enlarge)
        {
            int id = 0;
            using (var output = Console.OpenStandardOutput())
            {
                try
                {
                    var png = Wire.ReadImage(Console.OpenStandardInput(), out id);
                    var result = Recognize(png, enlarge);
                    Wire.Text(output, id, result.Text, result.ScaleFallback);
                }
                catch (Exception e)
                {
                    if (id <= 0) return 2;
                    var expected = e as WorkerError;
                    Wire.Error(output, id, expected == null ? "WINDOWS" : expected.Code);
                }
            }
            return 0;
        }
    }
}
