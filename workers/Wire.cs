using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Web.Script.Serialization;

namespace LightSnap.Ocr
{
    // One request and one response per worker process. No locale-dependent text I/O.
    static class Wire
    {
        public const int MaxPng = 32 * 1024 * 1024;
        const int MaxText = 2 * 1024 * 1024;
        static readonly Encoding Utf8 = new UTF8Encoding(false, true);

        static byte[] Read(Stream input, int count)
        {
            var bytes = new byte[count];
            int offset = 0;
            while (offset < count)
            {
                int received = input.Read(bytes, offset, count - offset);
                if (received <= 0) throw new EndOfStreamException();
                offset += received;
            }
            return bytes;
        }

        static Dictionary<string, object> Header(Stream input)
        {
            int size = BitConverter.ToInt32(Read(input, 4), 0);
            if (size <= 0 || size > 16384) throw new InvalidDataException();
            var serializer = new JavaScriptSerializer { RecursionLimit = 4 };
            var h = serializer.Deserialize<Dictionary<string, object>>(Utf8.GetString(Read(input, size)));
            if (h == null || !Equals(h["v"], 1) || !(h["id"] is int) || (int)h["id"] < 1 ||
                !(h["payloadBytes"] is int) || (int)h["payloadBytes"] < 0) throw new InvalidDataException();
            return h;
        }

        public static byte[] ReadImage(Stream input, out int id)
        {
            var h = Header(input);
            id = (int)h["id"];
            int n = (int)h["payloadBytes"];
            if (!Equals(h["kind"], "ocr") || !Equals(h["format"], "png") ||
                n == 0 || n > MaxPng) throw new InvalidDataException();
            return Read(input, n);
        }

        public static Recognition ReadText(Stream input, int id)
        {
            var h = Header(input);
            int n = (int)h["payloadBytes"];
            if (!Equals(h["id"], id)) throw new InvalidDataException();
            if (Equals(h["kind"], "error") && n == 0)
                throw new WorkerError(h["code"] as string);
            if (!Equals(h["kind"], "text") || !Equals(h["format"], "utf8") ||
                n > MaxText) throw new InvalidDataException();
            string text = Utf8.GetString(Read(input, n));
            if (text.IndexOf('\0') >= 0) throw new InvalidDataException();
            object fallback;
            return new Recognition {
                Text = text,
                ScaleFallback = h.TryGetValue("scaleFallback", out fallback) && Equals(fallback, true)
            };
        }

        static void Send(Stream output, object header, byte[] payload)
        {
            byte[] bytes = Utf8.GetBytes(new JavaScriptSerializer().Serialize(header));
            output.Write(BitConverter.GetBytes(bytes.Length), 0, 4);
            output.Write(bytes, 0, bytes.Length);
            output.Write(payload, 0, payload.Length);
            output.Flush();
        }

        public static void Image(Stream output, int id, byte[] png)
        {
            if (png.Length == 0 || png.Length > MaxPng) throw new InvalidDataException();
            Send(output, new {v=1, id, kind="ocr", format="png", payloadBytes=png.Length}, png);
        }

        public static void Text(Stream output, int id, string text, bool scaleFallback = false)
        {
            byte[] bytes = Utf8.GetBytes(text);
            if (bytes.Length > MaxText) throw new WorkerError("TRUNCATED");
            Send(output, new {v=1, id, kind="text", format="utf8", payloadBytes=bytes.Length, scaleFallback}, bytes);
        }

        public static void Error(Stream output, int id, string code)
        {
            Send(output, new {v=1, id, kind="error", code, payloadBytes=0}, new byte[0]);
        }
    }

    sealed class Recognition
    {
        public string Text;
        public bool ScaleFallback;
    }

    sealed class WorkerError : Exception
    {
        public readonly string Code;
        public WorkerError(string code) { Code = code; }
    }
}
