using System;
using Drawing = System.Drawing;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Ports;
using System.Net;
using System.Text;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Markup;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Runtime.InteropServices;
using Microsoft.Win32;
using System.Windows.Interop;
using IoPath = System.IO.Path;
using System.Windows.Threading;
using System.Web.Script.Serialization;

namespace HoloStation
{
    static class Palette
    {
        public static readonly SolidColorBrush Canvas = B(0x0A, 0x10, 0x1A);
        public static readonly SolidColorBrush Side = B(0x10, 0x18, 0x24);
        public static readonly SolidColorBrush Card = B(0x11, 0x1C, 0x29);
        public static readonly SolidColorBrush Ink = B(0xEC, 0xF4, 0xFC);
        public static readonly SolidColorBrush Muted = B(0x8D, 0xA1, 0xB8);
        public static readonly SolidColorBrush Hair = B(0x26, 0x38, 0x4B);
        public static readonly SolidColorBrush Well = B(0x16, 0x23, 0x34);
        public static readonly SolidColorBrush Blue = B(0x32, 0xD9, 0xE9);
        public static readonly SolidColorBrush BlueHot = B(0x7B, 0xEE, 0xFF);
        public static readonly SolidColorBrush On = B(0x06, 0x21, 0x28);
        public static readonly SolidColorBrush Chip = B(0x16, 0x23, 0x34);
        public static readonly SolidColorBrush ChipHot = B(0x1C, 0x33, 0x44);
        public static readonly SolidColorBrush Pick = B(0x17, 0x35, 0x44);
        public static readonly SolidColorBrush Green = B(0x57, 0xE3, 0xAC);
        public static readonly SolidColorBrush Red = B(0xFF, 0x72, 0x7D);
        public static readonly SolidColorBrush Orange = B(0xFF, 0xBF, 0x69);
        public static readonly FontFamily Face = new FontFamily("Segoe UI, Microsoft YaHei UI");
        static SolidColorBrush B(byte r, byte g, byte b)
        {
            var brush = new SolidColorBrush(Color.FromRgb(r, g, b));
            brush.Freeze();
            return brush;
        }
    }

    static class Json
    {
        static readonly JavaScriptSerializer Ser = new JavaScriptSerializer();
        public static string Stringify(object value) { return Ser.Serialize(value); }
        public static Dictionary<string, object> Parse(string text)
        {
            return Ser.Deserialize<Dictionary<string, object>>(text);
        }
        public static Dictionary<string, object> Map(object value)
        {
            return value as Dictionary<string, object>;
        }
        public static string Str(Dictionary<string, object> map, string key)
        {
            object value;
            if (map == null || !map.TryGetValue(key, out value) || value == null) return "";
            return Convert.ToString(value);
        }
        public static bool Bool(object value)
        {
            if (value is bool) return (bool)value;
            return false;
        }
        public static int Int(object value)
        {
            if (value == null) return 0;
            return Convert.ToInt32(value);
        }
        public static double Num(object value)
        {
            if (value == null) return 0;
            return Convert.ToDouble(value, CultureInfo.InvariantCulture);
        }
        public static IEnumerable Items(object value)
        {
            var list = value as ArrayList;
            if (list == null) yield break;
            foreach (var item in list) yield return item;
        }
    }

    sealed class Row
    {
        public string Key;
        public string Title;
        public string Meta;
    }

    sealed class PickList : Border
    {
        readonly StackPanel stack = new StackPanel();
        public string SelectedKey;
        public event Action<string> Picked;
        public PickList()
        {
            Background = Palette.Card;
            CornerRadius = new CornerRadius(16);
            SnapsToDevicePixels = true;
            var scroll = new ScrollViewer
            {
                VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
                Padding = new Thickness(6, 6, 6, 6),
                Content = stack
            };
            Child = scroll;
        }
        public void SetItems(IList<Row> rows)
        {
            if (IsMouseOver) return;
            var keep = SelectedKey;
            stack.Children.Clear();
            SelectedKey = null;
            if (rows.Count == 0)
            {
                stack.Children.Add(new TextBlock { Text = "这里还是空的", FontSize = 13, Foreground = Palette.Muted, Margin = new Thickness(12, 10, 12, 0) });
                return;
            }
            foreach (var row in rows)
            {
                var title = new TextBlock { Text = row.Title, FontSize = 13, Foreground = Palette.Ink, VerticalAlignment = VerticalAlignment.Center };
                var meta = new TextBlock { Text = row.Meta ?? "", FontSize = 12, Foreground = Palette.Muted, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(12, 0, 0, 0) };
                var grid = new Grid();
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                Grid.SetColumn(meta, 1);
                grid.Children.Add(title);
                grid.Children.Add(meta);
                var item = new Border
                {
                    CornerRadius = new CornerRadius(10),
                    Padding = new Thickness(12, 8, 12, 8),
                    Margin = new Thickness(2, 1, 2, 1),
                    Background = Brushes.Transparent,
                    Cursor = Cursors.Hand,
                    Child = grid,
                    Tag = row.Key
                };
                item.MouseEnter += delegate
                {
                    if ((string)item.Tag != SelectedKey) item.Background = Palette.Well;
                };
                item.MouseLeave += delegate
                {
                    item.Background = (string)item.Tag == SelectedKey ? Palette.Pick : Brushes.Transparent;
                };
                item.MouseLeftButtonUp += delegate
                {
                    SelectedKey = (string)item.Tag;
                    foreach (Border other in stack.Children)
                        other.Background = (string)other.Tag == SelectedKey ? Palette.Pick : Brushes.Transparent;
                    if (Picked != null) Picked(SelectedKey);
                };
                if (row.Key == keep)
                {
                    SelectedKey = keep;
                    item.Background = Palette.Pick;
                }
                stack.Children.Add(item);
            }
        }
    }

    static class BootGif
    {
        const int Width = 428, Height = 142, Frames = 20, DelayProperty = 0x5100;
        const int SlotBytes = 160 * 1024;
        static readonly long[] Qualities = { 90, 82, 74, 65, 54, 42, 30, 20, 12, 6 };

        public static byte[] Encode(string file)
        {
            if (new FileInfo(file).Length > 16 * 1024 * 1024)
                throw new InvalidDataException("请选择 16 MB 以内的 GIF。");
            using (var image = Drawing.Image.FromFile(file))
            using (var output = new MemoryStream())
            {
                if (image.RawFormat.Guid != Drawing.Imaging.ImageFormat.Gif.Guid ||
                    (long)image.Width * image.Height > 8000000)
                    throw new InvalidDataException("请选择不超过 800 万像素的 GIF。");
                var dimension = Drawing.Imaging.FrameDimension.Time;
                int count = image.GetFrameCount(dimension);
                if (count < 2 || count > 600)
                    throw new InvalidDataException("请选择 2～600 帧的动态 GIF。");
                byte[] delays = Array.IndexOf(image.PropertyIdList, DelayProperty) >= 0
                    ? image.GetPropertyItem(DelayProperty).Value : new byte[0];
                var end = new long[count];
                long duration = 0;
                for (int i = 0; i < count; ++i)
                {
                    int delay = delays.Length >= (i + 1) * sizeof(int) ? BitConverter.ToInt32(delays, i * sizeof(int)) : 10;
                    duration += delay > 0 ? delay : 10;
                    end[i] = duration;
                }
                var codec = Array.Find(Drawing.Imaging.ImageCodecInfo.GetImageEncoders(),
                    c => c.FormatID == Drawing.Imaging.ImageFormat.Jpeg.Guid);
                if (codec == null) throw new InvalidDataException("系统缺少 JPEG 编码器。");
                foreach (long quality in Qualities)
                {
                    output.SetLength(0);
                    int index = 0;
                    using (var options = new Drawing.Imaging.EncoderParameters(1))
                    {
                        options.Param[0] = new Drawing.Imaging.EncoderParameter(Drawing.Imaging.Encoder.Quality, quality);
                        for (int i = 0; i < Frames; ++i)
                        {
                            while (index < count - 1 && end[index] <= duration * i / Frames) ++index;
                            image.SelectActiveFrame(dimension, index);
                            WriteFrame(image, output, codec, options);
                            if (output.Length > SlotBytes) break;
                        }
                    }
                    if (output.Length <= SlotBytes)
                    {
                        output.SetLength(SlotBytes);
                        return output.ToArray();
                    }
                }
                throw new InvalidDataException("动画细节过多，请选背景更简洁的 GIF。");
            }
        }

        static void WriteFrame(Drawing.Image image, Stream output,
            Drawing.Imaging.ImageCodecInfo codec, Drawing.Imaging.EncoderParameters options)
        {
            using (var bitmap = new Drawing.Bitmap(Width, Height, Drawing.Imaging.PixelFormat.Format24bppRgb))
            {
                using (var g = Drawing.Graphics.FromImage(bitmap))
                {
                    g.Clear(Drawing.Color.Black);
                    g.InterpolationMode = Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
                    float fit = Math.Min((float)Width / image.Width, (float)Height / image.Height);
                    float w = image.Width * fit;
                    float h = image.Height * fit;
                    g.DrawImage(image, (Width - w) / 2, (Height - h) / 2, w, h);
                }
                using (var frame = new MemoryStream())
                {
                    bitmap.Save(frame, codec, options);
                    byte[] size = BitConverter.GetBytes((int)frame.Length);
                    output.Write(size, 0, size.Length);
                    frame.WriteTo(output);
                }
            }
        }

        public static uint Checksum(byte[] data)
        {
            uint crc = UInt32.MaxValue;
            foreach (byte b in data)
            {
                crc ^= b;
                for (int i = 0; i < 8; ++i)
                    crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0xedb88320U : 0U);
            }
            return ~crc;
        }
    }

    sealed class DeviceLink
    {
        readonly object gate = new object();
        SerialPort port;
        readonly StringBuilder buffer = new StringBuilder();
        public bool IsOpen { get { lock (gate) return port != null && port.IsOpen; } }
        public void Open(string name)
        {
            lock (gate)
            {
                CloseUnlocked();
                var next = new SerialPort(name, 115200) { ReadBufferSize = 32768, Encoding = Encoding.UTF8, NewLine = "\n", ReadTimeout = 200, WriteTimeout = 1500, DtrEnable = false, RtsEnable = false };
                next.Open();
                next.DtrEnable = false;
                next.RtsEnable = false;
                port = next;
                buffer.Length = 0;
            }
        }
        public void Close() { lock (gate) CloseUnlocked(); }
        void CloseUnlocked()
        {
            if (port == null) return;
            try { if (port.IsOpen) port.Close(); } catch { }
            port.Dispose();
            port = null;
        }
        public void WriteJson(object command)
        {
            lock (gate)
            {
                if (port == null || !port.IsOpen) throw new InvalidOperationException("请先连接设备。");
                port.WriteLine(Json.Stringify(command));
            }
        }
        public List<string> ReadLines()
        {
            var lines = new List<string>();
            lock (gate)
            {
                if (port == null || !port.IsOpen) return lines;
                var chunk = port.ReadExisting();
                if (string.IsNullOrEmpty(chunk)) return lines;
                buffer.Append(chunk);
                if (buffer.Length > 65536) buffer.Remove(0, buffer.Length - 32768);
                for (;;)
                {
                    var text = buffer.ToString();
                    var at = text.IndexOf('\n');
                    if (at < 0) break;
                    lines.Add(text.Substring(0, at).Trim('\r'));
                    buffer.Remove(0, at + 1);
                }
            }
            return lines;
        }
        public void Present(byte[] frame)
        {
            const int raw = 360;
            lock (gate)
            {
                if (port == null || !port.IsOpen) return;
                for (int offset = 0; offset < frame.Length; offset += raw)
                {
                    int n = Math.Min(raw, frame.Length - offset);
                    var slice = new byte[n];
                    Buffer.BlockCopy(frame, offset, slice, 0, n);
                    var body = new Dictionary<string, object>();
                    body["offset"] = offset;
                    body["data"] = Convert.ToBase64String(slice);
                    body["flush"] = offset + n >= frame.Length;
                    port.WriteLine(Json.Stringify(new Dictionary<string, object> { { "present", body } }));
                    if (!WaitAck()) return;
                }
            }
        }
        public void UploadBoot(byte[] clip, Action<int> progress)
        {
            const int chunk = 432;
            uint crc = BootGif.Checksum(clip);
            lock (gate)
            {
                if (port == null || !port.IsOpen) throw new IOException("USB 已断开。");
                for (int offset = 0; offset < clip.Length; offset += chunk)
                {
                    int length = Math.Min(chunk, clip.Length - offset);
                    string data = Convert.ToBase64String(clip, offset, length);
                    port.WriteLine(Json.Stringify(new { bootAnim = new { offset, data, crc, width = 428 } }));
                    if (!WaitAck(offset == 0 ? 8000 : 2500))
                        throw new IOException("设备未确认动画数据，请检查连接和设备状态后重新导入。");
                    progress((offset + length) * 100 / clip.Length);
                }
            }
        }
        bool WaitAck(int timeout = 500)
        {
            var until = DateTime.UtcNow.AddMilliseconds(timeout);
            var scan = 0;
            while (DateTime.UtcNow < until)
            {
                var chunk = port.ReadExisting();
                if (!string.IsNullOrEmpty(chunk)) buffer.Append(chunk);
                var text = buffer.ToString();
                var at = scan;
                while (at < text.Length)
                {
                    var hit = text.IndexOf("HS_REPLY:", at, StringComparison.Ordinal);
                    if (hit < 0)
                    {
                        scan = Math.Max(0, text.Length - 9);
                        break;
                    }
                    var nl = text.IndexOf('\n', hit);
                    if (nl < 0)
                    {
                        scan = hit;
                        break;
                    }
                    var line = text.Substring(hit, nl - hit);
                    if (line.IndexOf("\"ok\":true", StringComparison.Ordinal) >= 0 || line.IndexOf("\"error\"", StringComparison.Ordinal) >= 0)
                    {
                        buffer.Remove(hit, nl - hit + 1);
                        return line.IndexOf("\"ok\":true", StringComparison.Ordinal) >= 0;
                    }
                    at = nl + 1;
                }
                Thread.Sleep(8);
            }
            return false;
        }
        public void ClearScreen()
        {
            lock (gate)
            {
                if (port == null || !port.IsOpen) return;
                port.WriteLine(Json.Stringify(new Dictionary<string, object> { { "present", new Dictionary<string, object> { { "clear", true } } } }));
            }
        }
        public bool Capture(string name, string word)
        {
            var deadline = DateTime.UtcNow.AddSeconds(8);
            while (DateTime.UtcNow < deadline)
            {
                SerialPort probe = null;
                try
                {
                    probe = new SerialPort(name, 115200) { Encoding = Encoding.UTF8, NewLine = "\n", ReadTimeout = 50, WriteTimeout = 200, DtrEnable = false, RtsEnable = false };
                    probe.Open();
                    probe.DtrEnable = false;
                    probe.RtsEnable = true;
                    Thread.Sleep(100);
                    probe.RtsEnable = false;
                    var text = "";
                    var until = DateTime.UtcNow.AddMilliseconds(2200);
                    while (DateTime.UtcNow < until)
                    {
                        try { probe.WriteLine(word); } catch { break; }
                        Thread.Sleep(30);
                        try { text += probe.ReadExisting(); } catch { }
                        if (text.Contains("APP_HELD") || text.Contains("APP_RUN")) return true;
                    }
                }
                catch { Thread.Sleep(120); }
                finally
                {
                    if (probe != null)
                    {
                        try { if (probe.IsOpen) probe.Close(); } catch { }
                        probe.Dispose();
                    }
                }
            }
            return false;
        }
    }

    sealed class FramePump
    {
        readonly DeviceLink link;
        readonly object queue = new object();
        byte[] pending;
        bool clear;
        bool alive = true;
        string ip = "";
        DateTime wifiRetry = DateTime.MinValue;
        public FramePump(DeviceLink link)
        {
            this.link = link;
            var thread = new Thread(Loop) { IsBackground = true, Name = "holo-frame" };
            thread.Start();
        }
        public void SetIp(string value) { ip = value ?? ""; }
        public void Submit(byte[] frame)
        {
            lock (queue) pending = frame;
        }
        public void Clear()
        {
            lock (queue) { pending = null; clear = true; }
        }
        void Loop()
        {
            while (alive)
            {
                byte[] frame = null;
                var doClear = false;
                lock (queue)
                {
                    frame = pending;
                    pending = null;
                    doClear = clear;
                    clear = false;
                }
                if (doClear)
                {
                    TryClear();
                    Thread.Sleep(40);
                    continue;
                }
                if (frame == null)
                {
                    Thread.Sleep(30);
                    continue;
                }
                if (!TryWifi(frame, false))
                {
                    try { link.Present(frame); } catch { }
                }
            }
        }
        bool TryWifi(byte[] frame, bool clearing)
        {
            var host = ip;
            if (string.IsNullOrEmpty(host) || DateTime.UtcNow < wifiRetry) return false;
            try
            {
                var url = clearing ? "http://" + host + "/api/present/clear" : "http://" + host + "/api/present";
                var request = (HttpWebRequest)WebRequest.Create(url);
                request.Method = "POST";
                request.Timeout = 800;
                request.ReadWriteTimeout = 800;
                request.Proxy = null;
                if (clearing || frame == null)
                {
                    request.ContentLength = 0;
                }
                else
                {
                    request.ContentType = "application/octet-stream";
                    request.ContentLength = frame.Length;
                    using (var stream = request.GetRequestStream()) stream.Write(frame, 0, frame.Length);
                }
                using (var response = request.GetResponse()) { }
                return true;
            }
            catch
            {
                wifiRetry = DateTime.UtcNow.AddSeconds(4);
                return false;
            }
        }
        void TryClear()
        {
            if (!TryWifi(null, true))
            {
                try { link.ClearScreen(); } catch { }
            }
        }
    }

    sealed class NoticeWindow : Window
    {
        readonly FramePump pump;
        readonly string mode;
        readonly string source;
        readonly Canvas sky = new Canvas { IsHitTestVisible = false };
        readonly List<Spark> sparks = new List<Spark>();
        readonly DispatcherTimer paint = new DispatcherTimer();
        int tick;
        bool closing;
        public NoticeWindow(FramePump pump, string mode, string source)
        {
            this.pump = pump;
            this.mode = mode;
            this.source = source;
            Width = 420;
            Height = 248;
            WindowStyle = WindowStyle.None;
            AllowsTransparency = true;
            ResizeMode = ResizeMode.NoResize;
            ShowInTaskbar = false;
            Topmost = true;
            Background = Brushes.Transparent;
            var done = mode == "done";
            var name = source == "codex" ? "Codex" : "Cursor";
            var shell = new Border
            {
                Background = done ? ColorBrush(0x0C, 0x0C, 0x10) : ColorBrush(0x1C, 0x14, 0x0C),
                CornerRadius = new CornerRadius(22),
                BorderBrush = ColorBrush(0xFF, 0xFF, 0xFF, 0x18),
                BorderThickness = new Thickness(1),
                ClipToBounds = true
            };
            var root = new Grid();
            root.Children.Add(sky);
            var body = new StackPanel { Margin = new Thickness(28, 26, 28, 22), VerticalAlignment = VerticalAlignment.Bottom };
            body.Children.Add(new TextBlock
            {
                Text = done ? "已经完成" : "需要确认",
                Foreground = Brushes.White,
                FontFamily = Palette.Face,
                FontSize = 28,
                FontWeight = FontWeights.SemiBold
            });
            body.Children.Add(new TextBlock
            {
                Text = done ? name + " 这一轮已经做完。打开它看结果即可。" : "打开 " + name + " 即可继续。这次操作会一直等你。",
                Foreground = ColorBrush(0xD8, 0xD8, 0xDE),
                FontFamily = Palette.Face,
                FontSize = 13,
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 6, 0, 16)
            });
            var buttons = new StackPanel { Orientation = Orientation.Horizontal };
            buttons.Children.Add(Pill("打开 " + name, true, OpenAgent));
            buttons.Children.Add(Pill("关闭", false, CloseNotice));
            body.Children.Add(buttons);
            root.Children.Add(body);
            shell.Child = root;
            Content = shell;
            var area = SystemParameters.WorkArea;
            Left = area.Right - Width - 28;
            Top = area.Bottom - Height - 28;
            paint.Interval = TimeSpan.FromMilliseconds(16);
            paint.Tick += delegate { Step(); };
            paint.Start();
            if (done) Launch(210, 70);
            Closed += delegate { paint.Stop(); };
        }
        void OpenAgent()
        {
            try
            {
                var path = FindAgent(source);
                if (!string.IsNullOrEmpty(path)) Process.Start(path);
            }
            catch { }
            CloseNotice();
        }
        void CloseNotice()
        {
            if (closing) return;
            closing = true;
            pump.Clear();
            Close();
        }
        void Launch(double x, double y)
        {
            var colors = new[] { Color.FromRgb(255, 214, 90), Color.FromRgb(255, 255, 255), Color.FromRgb(90, 220, 190), Color.FromRgb(120, 180, 255), Color.FromRgb(255, 140, 160) };
            var random = new Random();
            for (var i = 0; i < 28; i++)
            {
                var angle = random.NextDouble() * Math.PI * 2;
                var speed = 1.2 + random.NextDouble() * 2.4;
                var dot = new Ellipse { Width = 4, Height = 4, Fill = new SolidColorBrush(colors[i % colors.Length]) };
                sky.Children.Add(dot);
                sparks.Add(new Spark { Dot = dot, X = x, Y = y, Vx = Math.Cos(angle) * speed, Vy = Math.Sin(angle) * speed - 1.2, Life = 1 });
            }
        }
        void Step()
        {
            tick++;
            if (mode == "done" && (tick == 18 || tick == 40)) Launch(120 + (tick % 2) * 160, 54);
            foreach (var spark in sparks)
            {
                if (spark.Life <= 0) continue;
                spark.X += spark.Vx;
                spark.Y += spark.Vy;
                spark.Vy += 0.045;
                spark.Life -= 0.012;
                Canvas.SetLeft(spark.Dot, spark.X);
                Canvas.SetTop(spark.Dot, spark.Y);
                spark.Dot.Opacity = Math.Max(0, spark.Life);
            }
        }
        static string FindAgent(string source)
        {
            if (source == "codex")
            {
                foreach (var process in Process.GetProcesses())
                {
                    try
                    {
                        if (process.ProcessName.Equals("codex", StringComparison.OrdinalIgnoreCase) && process.MainModule != null)
                            return process.MainModule.FileName;
                    }
                    catch { }
                }
                var root = IoPath.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OpenAI", "Codex", "bin");
                if (Directory.Exists(root))
                {
                    var found = Directory.GetFiles(root, "codex.exe", SearchOption.AllDirectories);
                    if (found.Length > 0) return found[0];
                }
                return null;
            }
            var cursor = IoPath.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "cursor", "Cursor.exe");
            return File.Exists(cursor) ? cursor : null;
        }
        static SolidColorBrush ColorBrush(byte r, byte g, byte b, byte a)
        {
            var brush = new SolidColorBrush(Color.FromArgb(a, r, g, b));
            brush.Freeze();
            return brush;
        }
        static SolidColorBrush ColorBrush(byte r, byte g, byte b) { return ColorBrush(r, g, b, 255); }
        static Border Pill(string text, bool primary, Action click)
        {
            var label = new TextBlock { Text = text, Foreground = primary ? Brushes.White : Brushes.White, FontFamily = Palette.Face, FontSize = 13, FontWeight = FontWeights.Medium };
            var pill = new Border
            {
                Background = primary ? Palette.Blue : ColorBrush(0xFF, 0xFF, 0xFF, 0x22),
                CornerRadius = new CornerRadius(16),
                Padding = new Thickness(16, 8, 16, 8),
                Margin = new Thickness(0, 0, 8, 0),
                Cursor = Cursors.Hand,
                Child = label
            };
            pill.MouseEnter += delegate { pill.Opacity = 0.88; };
            pill.MouseLeave += delegate { pill.Opacity = 1; };
            pill.MouseLeftButtonUp += delegate { click(); };
            return pill;
        }
        sealed class Spark
        {
            public Ellipse Dot;
            public double X, Y, Vx, Vy, Life;
        }
    }

    sealed class Shell : Window
    {
        readonly DeviceLink link = new DeviceLink();
        readonly FramePump pump;
        readonly StringBuilder log = new StringBuilder();
        readonly DispatcherTimer timer = new DispatcherTimer();
        readonly Dictionary<string, Grid> pages = new Dictionary<string, Grid>();
        readonly List<Border> nav = new List<Border>();
        TextBlock usbHint;
        TextBlock connectLabel;
        string usbPort = "";
        bool userPaused;
        DateTime reopenAfter = DateTime.MinValue;
        DateTime nextUsbProbe = DateTime.MinValue;
        TextBlock heroTitle;
        TextBlock heroDetail;
        Ellipse heroDot;
        readonly Dictionary<string, TextBlock> watts = new Dictionary<string, TextBlock>();
        readonly Dictionary<string, TextBlock> subs = new Dictionary<string, TextBlock>();
        PickList nearby;
        PickList saved;
        PickList ble;
        Border bleScan;
        StackPanel bleGroup;
        TextBox ssid;
        PasswordBox secret;
        TextBox revealed;
        bool showPassword;
        ComboBox locationMode;
        TextBox city, lat, lon, zone;
        TextBlock weatherText;
        TextBlock note;
        TextBlock alertTitle;
        TextBlock alertBody;
        string deviceIp = "";
        string logFail = "";
        bool firmwareKeepsPassword;
        string savedPassword = "";
        DateTime lastQuery = DateTime.MinValue;
        string alertSeen = "";
        NoticeWindow notice;
        CheckBox tipsBox;
        bool tipsOn = true;
        bool tipsSync;
        readonly List<double[]> curve = new List<double[]>();
        Canvas curveHost;
        readonly List<Tuple<string, int, CheckBox>> chargeOptions = new List<Tuple<string, int, CheckBox>>();
        Panel chargeFields;
        Panel chargePdFields;
        static readonly string[] PdKeys = { "pd5vMa", "pd9vMa", "pd12vMa", "pd15vMa", "pd20vMa",
            "pps0Ma", "pps1Ma", "pps2Ma" };
        static readonly string[] PdNames = { "5 V", "9 V", "12 V", "15 V", "20 V", "PPS 0", "PPS 1", "PPS 2" };
        static readonly string[] DualKeys = { "dualC1Ma", "dualA1Ma" };
        static readonly int[] DualValues = { 1500, 2000, 2400, 3000 };
        static readonly string[] AuxNames = { "C2", "A2" };
        static readonly string[] AuxKeys = { "c2MaxW", "a2MaxW" };
        static readonly Dictionary<string, object> ChargeDefaults = new Dictionary<string, object> {
            { "protocols", 255 }, { "legacy", 254 }, { "pdProfiles", 254 }, { "pdVersion", 8 },
            { "pd5vMa", 3000 }, { "pd9vMa", 3000 }, { "pd12vMa", 3000 }, { "pd15vMa", 3000 },
            { "pd20vMa", 5000 }, { "pps0Ma", 3000 }, { "pps1Ma", 3000 }, { "pps2Ma", 5000 },
            { "dualC1Ma", 3000 }, { "dualA1Ma", 3000 }, { "c2MaxW", 65 }, { "a2MaxW", 65 }
        };
        readonly TextBox[] pdInputs = new TextBox[PdKeys.Length];
        readonly ComboBox[] dualInputs = new ComboBox[DualKeys.Length];
        readonly TextBox[] auxInputs = new TextBox[AuxKeys.Length];
        readonly TextBlock[] auxRead = new TextBlock[AuxKeys.Length];
        Panel sharedFields;
        TextBlock sharedRead;
        Dictionary<string, object> chargeLast;
        ComboBox chargePdVersion;
        TextBlock chargeState;
        TextBlock diagStatus, diagSummary;
        TextBox diagEvents, chargeHistory;
        TextBlock chargeLogHint, chargeAlarmText;
        Border chargeAlarm;
        string lastAlarmId;
        CheckBox chargePdToggle;
        bool chargeAvailable;
        bool chargeDirty;
        bool chargeSync;
        Dictionary<string, object> chargeExpected;
        DateTime chargeSentAt;
        public Shell()
        {
            pump = new FramePump(link);
            Title = "PowerHub";
            Width = 1080;
            Height = 740;
            MinWidth = 960;
            MinHeight = 640;
            WindowStartupLocation = WindowStartupLocation.CenterScreen;
            WindowStyle = WindowStyle.SingleBorderWindow;
            ResizeMode = ResizeMode.CanResize;
            Background = Palette.Canvas;
            FontFamily = Palette.Face;
            UseLayoutRounding = true;
            SnapsToDevicePixels = true;
            TextOptions.SetTextFormattingMode(this, TextFormattingMode.Display);
            TextOptions.SetTextRenderingMode(this, TextRenderingMode.ClearType);
            var root = new Grid();
            root.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(252) });
            root.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            root.Children.Add(BuildSide());
            var content = BuildContent();
            Grid.SetColumn(content, 1);
            root.Children.Add(content);
            chargeAlarm = BuildChargeAlarm();
            Grid.SetColumnSpan(chargeAlarm, 2);
            root.Children.Add(chargeAlarm);
            Content = root;
            ShowPage("overview");
            timer.Interval = TimeSpan.FromMilliseconds(200);
            timer.Tick += Tick;
            timer.Start();
            Closed += delegate { timer.Stop(); link.Close(); if (notice != null) notice.Close(); };
        }
        UIElement BuildSide()
        {
            var side = new Grid { Background = Palette.Side };
            side.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            side.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
            side.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var head = new StackPanel { Margin = new Thickness(22, 22, 22, 8) };
            head.Children.Add(new TextBlock { Text = "POWERHUB", FontSize = 20, FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink });
            head.Children.Add(new TextBlock { Text = "智能桌面充", FontSize = 12, Foreground = Palette.Muted, Margin = new Thickness(0, 2, 0, 0) });
            side.Children.Add(head);
            var menu = new StackPanel { Margin = new Thickness(12, 18, 12, 0) };
            menu.Children.Add(Nav("实时监控", "overview"));
            menu.Children.Add(Nav("连接与配置", "wifi"));
            menu.Children.Add(Nav("芯片诊断", "diagnostics"));
            menu.Children.Add(Nav("天气", "weather"));
            menu.Children.Add(Nav("屏幕", "screen"));
            menu.Children.Add(Nav("散热与开机", "hardware"));
            Grid.SetRow(menu, 1);
            side.Children.Add(menu);
            var dock = new StackPanel { Margin = new Thickness(16, 0, 16, 20) };
            usbHint = new TextBlock { Text = "正在识别 USB", FontSize = 12, Foreground = Palette.Muted, Margin = new Thickness(4, 0, 0, 8), TextWrapping = TextWrapping.Wrap };
            dock.Children.Add(usbHint);
            var connect = Pill("连接", true, ToggleConnect);
            connect.HorizontalAlignment = HorizontalAlignment.Stretch;
            connect.Margin = new Thickness(0);
            connectLabel = (TextBlock)connect.Child;
            dock.Children.Add(connect);
            Grid.SetRow(dock, 2);
            side.Children.Add(dock);
            return side;
        }
        UIElement BuildContent()
        {
            var host = new Grid { Margin = new Thickness(8, 0, 0, 0) };
            host.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
            host.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var deck = new Grid { Margin = new Thickness(28, 28, 32, 8) };
            deck.Children.Add(Page("overview", Overview()));
            deck.Children.Add(Page("wifi", Wifi()));
            deck.Children.Add(Page("charge", AdvancedCharge()));
            deck.Children.Add(Page("diagnostics", ChargeDiagnostics()));
            deck.Children.Add(Page("weather", Weather()));
            deck.Children.Add(Page("screen", ScreenPage()));
            deck.Children.Add(Page("hardware", HardwarePage()));
            host.Children.Add(deck);
            note = new TextBlock { Text = "密码只保存在设备里。确认和完成会在这台电脑上弹出，设备屏幕用内置字体显示同样的提示。", Foreground = Palette.Muted, FontSize = 12, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(36, 0, 36, 18) };
            Grid.SetRow(note, 1);
            host.Children.Add(note);
            return host;
        }
        Grid Overview()
        {
            var page = new Grid();
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var hero = Card();
            hero.Padding = new Thickness(24, 20, 24, 20);
            var heroGrid = new Grid();
            heroDot = new Ellipse { Width = 10, Height = 10, Fill = Palette.Hair, Margin = new Thickness(0, 8, 0, 0), VerticalAlignment = VerticalAlignment.Top, HorizontalAlignment = HorizontalAlignment.Left };
            var text = new StackPanel { Margin = new Thickness(20, 0, 0, 0) };
            heroTitle = new TextBlock { Text = "未连接", FontSize = 28, FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink };
            heroDetail = new TextBlock { Text = "用 USB 接上后会自动连接，并保持这个窗口开着。", FontSize = 13, Foreground = Palette.Muted, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 6, 0, 0) };
            text.Children.Add(heroTitle);
            text.Children.Add(heroDetail);
            heroGrid.Children.Add(heroDot);
            heroGrid.Children.Add(text);
            hero.Child = heroGrid;
            page.Children.Add(hero);
            var metrics = Card();
            metrics.Margin = new Thickness(0, 16, 0, 0);
            metrics.Padding = new Thickness(8, 18, 8, 18);
            var metricRow = new UniformGrid { Columns = 4 };
            var captions = new Dictionary<string, string> { { "C1", "USB-C · SW3566" }, { "A1", "USB-A · SW3566" }, { "C2", "USB-C · SW3526" }, { "A2", "USB-A · SW3526" } };
            foreach (var name in new[] { "C1", "A1", "C2", "A2" })
            {
                var cell = new StackPanel { Margin = new Thickness(16, 0, 16, 0) };
                cell.Children.Add(new TextBlock { Text = name, FontSize = 12, Foreground = Palette.Muted });
                cell.Children.Add(new TextBlock { Text = captions[name], FontSize = 11, Foreground = Palette.Muted, Margin = new Thickness(0, 2, 0, 0) });
                var watt = new TextBlock { Text = "--", FontSize = 26, FontWeight = FontWeights.SemiBold, Foreground = Palette.Blue, Margin = new Thickness(0, 6, 0, 0) };
                var sub = new TextBlock { Text = "未检测", FontSize = 12, Foreground = Palette.Muted, Margin = new Thickness(0, 4, 0, 0) };
                watts[name] = watt;
                subs[name] = sub;
                cell.Children.Add(watt);
                cell.Children.Add(sub);
                metricRow.Children.Add(cell);
            }
            metrics.Child = metricRow;
            Grid.SetRow(metrics, 1);
            page.Children.Add(metrics);
            var alert = Card();
            alert.Margin = new Thickness(0, 16, 0, 0);
            alert.Padding = new Thickness(24, 18, 24, 18);
            alertTitle = new TextBlock { Text = "空闲", FontSize = 20, FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink };
            alertBody = new TextBlock { Text = "打开时，电脑右下角会弹出，设备屏幕用自己的字显示“请确认”或“已完成”。关掉后两边都不再提示。", FontSize = 13, Foreground = Palette.Muted, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 6, 0, 0) };
            tipsBox = new CheckBox { Content = "显示 AI 提示", IsChecked = true, Foreground = Palette.Ink, FontSize = 13, Margin = new Thickness(0, 12, 0, 0) };
            tipsBox.Checked += delegate { TipsChanged(); };
            tipsBox.Unchecked += delegate { TipsChanged(); };
            var alertStack = new StackPanel();
            alertStack.Children.Add(alertTitle);
            alertStack.Children.Add(alertBody);
            alertStack.Children.Add(tipsBox);
            alert.Child = alertStack;
            Grid.SetRow(alert, 2);
            page.Children.Add(alert);
            var chart = Card();
            chart.Margin = new Thickness(0, 16, 0, 0);
            chart.Padding = new Thickness(18, 14, 18, 14);
            var chartStack = new StackPanel();
            chartStack.Children.Add(new TextBlock { Text = "充电曲线", FontSize = 16, FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink });
            chartStack.Children.Add(new TextBlock { Text = "最近三分钟，每秒一个点。", FontSize = 12, Foreground = Palette.Muted, Margin = new Thickness(0, 4, 0, 8) });
            curveHost = new Canvas { Height = 150, Background = Palette.Well, ClipToBounds = true };
            chartStack.Children.Add(curveHost);
            var key = new TextBlock { FontSize = 12, Margin = new Thickness(0, 8, 0, 0) };
            key.Inlines.Add(new Run("总功率") { Foreground = Palette.Blue });
            key.Inlines.Add(new Run("   C1") { Foreground = Palette.Green });
            key.Inlines.Add(new Run("   A1") { Foreground = Palette.Orange });
            key.Inlines.Add(new Run("   C2") { Foreground = new SolidColorBrush(Color.FromRgb(138, 180, 255)) });
            key.Inlines.Add(new Run("   A2") { Foreground = Palette.Red });
            chartStack.Children.Add(key);
            chart.Child = chartStack;
            Grid.SetRow(chart, 3);
            page.Children.Add(chart);
            return page;
        }
        Grid Wifi()
        {
            var page = new Grid();
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            page.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            page.Children.Add(Heading("连接与配置", "Wi-Fi 最多记住 5 个。点选只填名称，保存后才切换。已记住的网络可以不填密码。开机自动连接信号最好的一个。"));
            var scan = Pill("扫描附近网络", false, delegate { Run(delegate { link.WriteJson(new Dictionary<string, object> { { "scanWiFi", new Dictionary<string, object>() } }); Note("正在扫描附近的 2.4 GHz 网络。", "good"); }); });
            scan.Margin = new Thickness(0, 16, 0, 0);
            scan.HorizontalAlignment = HorizontalAlignment.Left;
            Grid.SetRow(scan, 1);
            page.Children.Add(scan);
            var lists = new Grid { Margin = new Thickness(0, 16, 0, 0) };
            lists.ColumnDefinitions.Add(new ColumnDefinition());
            lists.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(16) });
            lists.ColumnDefinitions.Add(new ColumnDefinition());
            nearby = new PickList { Height = 196 };
            saved = new PickList { Height = 196 };
            nearby.Picked += delegate(string key) { ssid.Text = key; };
            saved.Picked += delegate(string key) { ssid.Text = key; };
            var left = Labeled("附近网络", nearby);
            var right = Labeled("已记住", saved);
            Grid.SetColumn(right, 2);
            lists.Children.Add(left);
            lists.Children.Add(right);
            Grid.SetRow(lists, 2);
            page.Children.Add(lists);
            var form = new StackPanel { Margin = new Thickness(0, 8, 0, 0) };
            ssid = new TextBox();
            secret = new PasswordBox { PasswordChar = '•', BorderThickness = new Thickness(0), Background = Brushes.Transparent, Foreground = Palette.Ink, FontSize = 14, VerticalAlignment = VerticalAlignment.Center, CaretBrush = Palette.Ink };
            revealed = new TextBox { Visibility = Visibility.Collapsed, BorderThickness = new Thickness(0), Background = Brushes.Transparent, FontSize = 14, Foreground = Palette.Ink, CaretBrush = Palette.Ink, VerticalAlignment = VerticalAlignment.Center };
            var passHost = new Grid();
            passHost.Children.Add(secret);
            passHost.Children.Add(revealed);
            var fields = new Grid { Margin = new Thickness(0, 12, 0, 0) };
            fields.ColumnDefinitions.Add(new ColumnDefinition());
            fields.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(12) });
            fields.ColumnDefinitions.Add(new ColumnDefinition());
            var nameBox = Labeled("名称", Field(ssid));
            var passBox = Labeled("密码", FieldHost(passHost));
            Grid.SetColumn(passBox, 2);
            fields.Children.Add(nameBox);
            fields.Children.Add(passBox);
            form.Children.Add(fields);
            var actions = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 12, 0, 0) };
            actions.Children.Add(Pill("保存并连接", true, SaveWifi));
            actions.Children.Add(Pill("显示密码", false, TogglePassword));
            actions.Children.Add(Pill("打开网页", false, OpenWeb));
            bleScan = Pill("扫描附近蓝牙", false, delegate { Run(delegate { link.WriteJson(new Dictionary<string, object> { { "scanBle", new Dictionary<string, object>() } }); Note("正在扫描附近蓝牙，大约 3 秒。", "good"); }); });
            actions.Children.Add(bleScan);
            form.Children.Add(actions);
            var advanced = Pill("高级充电", false, delegate { ShowPage("charge"); });
            advanced.Margin = new Thickness(0, 10, 0, 0);
            form.Children.Add(advanced);
            ble = new PickList { Height = 160, Margin = new Thickness(0, 16, 0, 0) };
            bleGroup = Labeled("附近蓝牙", ble);
            form.Children.Add(bleGroup);
            Grid.SetRow(form, 3);
            page.Children.Add(form);
            return page;
        }
        static TextBlock ChargeNote(string text)
        {
            return new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, Foreground = Palette.Muted,
                FontSize = 12, Margin = new Thickness(0, 6, 0, 6) };
        }
        StackPanel ChargeEntry(string label, Control input, double width)
        {
            var text = input as TextBox;
            if (text != null)
                text.TextChanged += delegate { EditCharge(); };
            else
            {
                var box = (ComboBox)input;
                box.Height = 40;
                box.FontSize = 13;
                box.Background = Palette.Well;
                box.Foreground = Palette.Ink;
                box.BorderThickness = new Thickness(0);
                Chrome.ApplyCombo(box);
                box.SelectionChanged += delegate { EditCharge(); };
            }
            var panel = Labeled(label, text == null ? (UIElement)input : Field(text));
            panel.Width = width;
            panel.Margin = new Thickness(0, 6, 12, 0);
            return panel;
        }
        WrapPanel AuxiliaryEntries()
        {
            var row = new WrapPanel();
            for (int i = 0; i < AuxKeys.Length; ++i)
            {
                auxInputs[i] = new TextBox();
                var column = ChargeEntry(AuxNames[i] + " · 20 V 等效电流（A）", auxInputs[i], 222);
                auxRead[i] = ChargeNote("");
                column.Children.Add(auxRead[i]);
                row.Children.Add(column);
            }
            return row;
        }
        Grid AdvancedCharge()
        {
            var stack = new StackPanel { Margin = new Thickness(0, 0, 6, 16) };
            var back = Pill("返回连接与配置", false, delegate { ShowPage("wifi"); });
            back.Margin = new Thickness(0, 0, 0, 12);
            stack.Children.Add(back);
            stack.Children.Add(Heading("高级充电", "按组设置电流。保存后拔下修改组的负载，等芯片确认再接入。"));
            var card = Card();
            card.Padding = new Thickness(16);
            card.Margin = new Thickness(0, 12, 0, 0);
            var fields = new StackPanel();
            fields.IsEnabled = false;
            chargeFields = fields;
            var shared = new StackPanel();
            sharedFields = shared;
            fields.Children.Add(shared);
            shared.Children.Add(ChargeNote("C1 / A1 · 共用 140 W　双口限流仅在同时接入时生效。28 V EPR 已关闭。"));
            var dual = new WrapPanel();
            for (int i = 0; i < DualKeys.Length; ++i)
            {
                var box = new ComboBox();
                dualInputs[i] = box;
                foreach (int ma in DualValues)
                    box.Items.Add((ma / 1000m).ToString("0.00", CultureInfo.InvariantCulture));
                dual.Children.Add(ChargeEntry((i == 0 ? "C1" : "A1") + " 双口限流（A）", box, 160));
            }
            shared.Children.Add(dual);
            sharedRead = ChargeNote("");
            shared.Children.Add(sharedRead);
            var pd = new StackPanel();
            chargePdFields = pd;
            pd.Children.Add(ChargeNote("C1 · PD 电流上限（A）　每档 0.05 A。5～15 V 最高 3 A，20 V 和 PPS 最高 5 A。"));
            var parameters = new WrapPanel();
            for (int i = 0; i < PdKeys.Length; ++i)
            {
                pdInputs[i] = new TextBox();
                parameters.Children.Add(ChargeEntry(PdNames[i], pdInputs[i], 100));
            }
            chargePdVersion = new ComboBox();
            chargePdVersion.Items.Add("5 V PPS 兼容（8）");
            chargePdVersion.Items.Add("芯片默认（6）");
            parameters.Children.Add(ChargeEntry("PD 版本参数", chargePdVersion, 178));
            pd.Children.Add(parameters);
            pd.Children.Add(ChargeLabels("启用的 PD 档位", "pdProfiles",
                new[] { "固定 9 V", "固定 12 V", "固定 15 V", "固定 20 V", "PPS 0", "PPS 1", "PPS 2", null }));
            shared.Children.Add(pd);
            shared.Children.Add(ChargeLabels("协议", "protocols",
                new[] { "PD", "UFCS", "QC 2.0", "QC 3.0", "QC 3+", "FCP", "高压 SCP", "低压 SCP" }));
            shared.Children.Add(ChargeLabels(null, "legacy",
                new[] { "VOOC 1.0", "VOOC 4.0", "SuperVOOC 2.0", "SFCP", "TFCP", "AFC", "PE", null }));
            shared.Children.Add(ChargeNote("VOOC 相关协议取决于芯片子型号。"));
            fields.Children.Add(ChargeNote("C2、A2 · 各 65 W　按 20 V 换算为 12～65 W 上限，每档 1 W。实际限流随协议变化，低压 SCP 除外。"));
            fields.Children.Add(AuxiliaryEntries());
            var actions = new WrapPanel { Margin = new Thickness(0, 12, 0, 0) };
            actions.Children.Add(Pill("保存充电设置", true, SaveCharge));
            actions.Children.Add(Pill("恢复默认值", false, RestoreChargeDefaults));
            fields.Children.Add(actions);
            card.Child = fields;
            stack.Children.Add(card);
            chargeState = new TextBlock { Text = "等待设备状态", Foreground = Palette.Muted, FontSize = 13,
                TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 10, 0, 0) };
            stack.Children.Add(chargeState);
            SetChargeControls(ChargeDefaults);
            var page = new Grid();
            page.Children.Add(new ScrollViewer { Content = stack, VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled });
            return page;
        }
        Border BuildChargeAlarm()
        {
            var panel = Card();
            panel.MaxWidth = 480;
            panel.HorizontalAlignment = HorizontalAlignment.Center;
            panel.VerticalAlignment = VerticalAlignment.Center;
            panel.BorderBrush = Palette.Red;
            panel.Padding = new Thickness(22);
            var stack = new StackPanel();
            stack.Children.Add(new TextBlock { Text = "充电异常提醒", Foreground = Palette.Red,
                FontWeight = FontWeights.SemiBold, FontSize = 18 });
            chargeAlarmText = new TextBlock { Margin = new Thickness(0, 14, 0, 18), FontSize = 14,
                LineHeight = 23, Foreground = Palette.Ink, TextWrapping = TextWrapping.Wrap };
            stack.Children.Add(chargeAlarmText);
            var actions = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
            actions.Children.Add(Pill("查看日志", false, delegate {
                chargeAlarm.Visibility = Visibility.Collapsed;
                ShowPage("diagnostics");
            }));
            actions.Children.Add(Pill("知道了", true, delegate { chargeAlarm.Visibility = Visibility.Collapsed; }));
            stack.Children.Add(actions);
            panel.Child = stack;
            return new Border { Background = new SolidColorBrush(Color.FromArgb(145, 3, 9, 16)),
                Child = panel, Visibility = Visibility.Collapsed };
        }
        Grid ChargeDiagnostics()
        {
            var stack = new StackPanel { Margin = new Thickness(0, 0, 6, 16) };
            stack.Children.Add(Heading("芯片诊断 · C1 / A1", "ESP32 通过 I²C 读取 SW3566。保护标志可能锁存。"));
            var card = Card();
            card.Margin = new Thickness(0, 14, 0, 0);
            card.Padding = new Thickness(16);
            var content = new StackPanel();
            diagStatus = new TextBlock { Text = "等待设备状态", FontSize = 14,
                Foreground = Palette.Blue, TextWrapping = TextWrapping.Wrap };
            diagSummary = new TextBlock { FontSize = 13, Foreground = Palette.Ink,
                TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 8, 0, 0),
                Visibility = Visibility.Collapsed, LineHeight = 21 };
            content.Children.Add(diagStatus);
            content.Children.Add(diagSummary);
            card.Child = content;
            stack.Children.Add(card);
            var historyRow = new DockPanel { Margin = new Thickness(0, 14, 0, 4) };
            var saveLog = Pill("保存当前读数", false, delegate {
                Run(delegate { link.WriteJson(new { saveChargeLog = true }); });
            });
            DockPanel.SetDock(saveLog, Dock.Right);
            historyRow.Children.Add(saveLog);
            historyRow.Children.Add(new TextBlock { Text = "充电日志", FontSize = 16, VerticalAlignment = VerticalAlignment.Center,
                FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink });
            stack.Children.Add(historyRow);
            chargeLogHint = new TextBlock { Text = "等待设备状态", FontSize = 12, Foreground = Palette.Muted,
                TextWrapping = TextWrapping.Wrap };
            stack.Children.Add(chargeLogHint);
            chargeHistory = DiagnosticBox();
            stack.Children.Add(chargeHistory);
            stack.Children.Add(new TextBlock { Text = "最近状态变化", FontSize = 16,
                FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink, Margin = new Thickness(0, 16, 0, 4) });
            stack.Children.Add(new TextBlock { Text = "按上电后的时间记录，最新在前，重启后清空。",
                FontSize = 12, Foreground = Palette.Muted, TextWrapping = TextWrapping.Wrap });
            diagEvents = DiagnosticBox();
            stack.Children.Add(diagEvents);
            var page = new Grid();
            page.Children.Add(new ScrollViewer { Content = stack, VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled });
            return page;
        }
        static TextBox DiagnosticBox()
        {
            return new TextBox { Text = "暂无记录", IsReadOnly = true, TextWrapping = TextWrapping.Wrap,
                FontSize = 13, Foreground = Palette.Ink, Background = Palette.Well, BorderBrush = Palette.Hair,
                MinHeight = 64, MaxHeight = 236, Padding = new Thickness(10), Margin = new Thickness(0, 8, 0, 0),
                VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
        }
        static string DiagnosticLines(Dictionary<string, object> diag, string key, string separator)
        {
            object value;
            if (diag == null || !diag.TryGetValue(key, out value)) return "";
            var lines = new List<string>();
            foreach (var entry in Json.Items(value))
            {
                var line = entry as string;
                if (!string.IsNullOrEmpty(line)) lines.Add(line);
            }
            return string.Join(separator, lines);
        }
        static string SystemHealth(Dictionary<string, object> data)
        {
            var lines = new List<string>();
            if (data.ContainsKey("wifiTxMaxDbm"))
            {
                var wifi = new List<string>();
                if (data.ContainsKey("wifiChannel")) wifi.Add("信道 " + Json.Str(data, "wifiChannel"));
                if (data.ContainsKey("wifiBandwidthMHz")) wifi.Add(Json.Str(data, "wifiBandwidthMHz") + " MHz");
                if (data.ContainsKey("wifiRssi")) wifi.Add(Json.Str(data, "wifiRssi") + " dBm");
                wifi.Add("发射上限 " + Json.Str(data, "wifiTxMaxDbm") + " dBm");
                if (data.ContainsKey("wifiPowerSave")) wifi.Add(Json.Bool(data["wifiPowerSave"]) ? "省电开" : "省电关");
                if (data.ContainsKey("wifiDisconnects")) wifi.Add("本次上电断连 " + Json.Str(data, "wifiDisconnects") + " 次");
                if (data.ContainsKey("wifiLastReason") && Json.Int(data["wifiLastReason"]) != 0)
                {
                    int reason = Json.Int(data["wifiLastReason"]);
                    wifi.Add("上次原因码 " + reason + (reason == 15 || reason == 204 ? "（握手超时）" : ""));
                }
                lines.Add("Wi-Fi · " + string.Join(" · ", wifi));
            }
            if (data.ContainsKey("freeHeap") && data.ContainsKey("largestHeap") && data.ContainsKey("minHeap"))
            {
                const double bytesPerKiB = 1024.0;
                lines.Add(string.Format("堆内存 · 可用 {0:F1} KiB · 最大连续块 {1:F1} KiB · 最低可用 {2:F1} KiB",
                    Json.Num(data["freeHeap"]) / bytesPerKiB, Json.Num(data["largestHeap"]) / bytesPerKiB,
                    Json.Num(data["minHeap"]) / bytesPerKiB));
                if (data.ContainsKey("minStack"))
                    lines.Add(string.Format("USB 任务 · 最小剩余栈 {0:F1} KiB", Json.Num(data["minStack"]) / bytesPerKiB));
            }
            return string.Join(Environment.NewLine, lines);
        }
        void ApplyChargeDiagnostics(Dictionary<string, object> data)
        {
            object value;
            var diag = data.TryGetValue("chargeDiagnostics", out value) ? Json.Map(value) : null;
            var status = Json.Str(diag, "status");
            diagStatus.Text = status.Length == 0 ? "当前固件未提供芯片诊断。" : status;
            var summary = DiagnosticLines(diag, "summary", Environment.NewLine);
            var health = SystemHealth(data);
            if (health.Length != 0) summary += (summary.Length != 0 ? Environment.NewLine : "") + health;
            diagSummary.Text = summary;
            diagSummary.Visibility = diagSummary.Text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
            var events = DiagnosticLines(diag, "events", Environment.NewLine + Environment.NewLine);
            if (events.Length == 0) events = "暂无记录";
            if (diagEvents.Text != events) diagEvents.Text = events;
            bool failed = diag != null && diag.TryGetValue("logError", out value) && Json.Bool(value);
            chargeLogHint.Text = diag == null || !diag.ContainsKey("history") ? "当前固件未提供掉电日志。" :
                failed ? "存储异常，部分记录可能无法在重启后恢复。" : "最近 8 条，断电保留。高压结束也可能是正常拔线。";
            chargeLogHint.Foreground = failed ? Palette.Red : Palette.Muted;
            var history = DiagnosticLines(diag, "history", Environment.NewLine + Environment.NewLine);
            if (history.Length == 0) history = "暂无记录";
            if (chargeHistory.Text != history) chargeHistory.Text = history;
            var id = Json.Str(diag, "alertId");
            var alert = Json.Str(diag, "alert");
            if (id.Length == 0 || alert.Length == 0 || id == lastAlarmId) return;
            lastAlarmId = id;
            chargeAlarmText.Text = alert;
            chargeAlarm.Visibility = Visibility.Visible;
        }
        void ChargeDiagnosticsDisconnected()
        {
            diagStatus.Text = "USB 已断开。下方保留上次收到的记录。";
            diagSummary.Visibility = Visibility.Collapsed;
        }
        StackPanel ChargeLabels(string title, string field, string[] labels)
        {
            var panel = new StackPanel();
            if (title != null)
                panel.Children.Add(new TextBlock { Text = title, FontSize = 14, FontWeight = FontWeights.SemiBold,
                    Foreground = Palette.Ink, Margin = new Thickness(0, 4, 0, 6) });
            var row = new WrapPanel();
            for (var index = 0; index < labels.Length; index++)
            {
                if (labels[index] == null) continue;
                var mask = 128 >> index;
                var box = new CheckBox { Content = labels[index], Foreground = Palette.Ink, FontSize = 13,
                    MinWidth = 106, Margin = new Thickness(0, 0, 10, 7) };
                box.Checked += delegate { EditCharge(); };
                box.Unchecked += delegate { EditCharge(); };
                if (field == "protocols" && mask == 128) chargePdToggle = box;
                chargeOptions.Add(Tuple.Create(field, mask, box));
                row.Children.Add(box);
            }
            panel.Children.Add(row);
            return panel;
        }
        void SetChargeControls(Dictionary<string, object> config)
        {
            chargeSync = true;
            foreach (var item in chargeOptions)
                item.Item3.IsChecked = (Json.Int(config[item.Item1]) & item.Item2) != 0;
            for (int i = 0; i < PdKeys.Length; ++i)
                pdInputs[i].Text = (Json.Int(config[PdKeys[i]]) / 1000m).ToString("0.00", CultureInfo.InvariantCulture);
            for (int i = 0; i < DualKeys.Length; ++i)
                dualInputs[i].SelectedIndex = Array.IndexOf(DualValues, Json.Int(config[DualKeys[i]]));
            for (int i = 0; i < AuxKeys.Length; ++i)
                auxInputs[i].Text = (Json.Int(config[AuxKeys[i]]) / 20m).ToString("0.00", CultureInfo.InvariantCulture);
            chargePdVersion.SelectedIndex = Json.Int(config["pdVersion"]) == 6 ? 1 : 0;
            chargePdFields.IsEnabled = chargePdToggle.IsChecked == true;
            chargeSync = false;
        }
        void EditCharge()
        {
            if (chargeSync || chargeState == null) return;
            chargeDirty = true;
            chargePdFields.IsEnabled = chargePdToggle.IsChecked == true;
            chargeState.Text = "有未保存的修改。";
        }
        void RestoreChargeDefaults()
        {
            SetChargeControls(ChargeDefaults);
            EditCharge();
        }
        static bool ChargeAmps(TextBox box, decimal min, decimal max, out decimal amps)
        {
            return decimal.TryParse(box.Text, NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out amps)
                && amps >= min && amps <= max && amps % 0.05m == 0;
        }
        Dictionary<string, object> ChargeRequest()
        {
            var config = new Dictionary<string, object> { { "protocols", 0 }, { "legacy", 0 }, { "pdProfiles", 0 },
                { "pdVersion", chargePdVersion.SelectedIndex == 1 ? 6 : 8 } };
            foreach (var item in chargeOptions)
                if (item.Item3.IsChecked == true) config[item.Item1] = Json.Int(config[item.Item1]) | item.Item2;
            decimal amps;
            for (int i = 0; i < PdKeys.Length; ++i)
            {
                decimal max = i < Array.IndexOf(PdKeys, "pd20vMa") ? 3m : 5m;
                if (!ChargeAmps(pdInputs[i], 0.5m, max, out amps))
                {
                    chargeState.Text = PdNames[i] + " 请输入 0.50 至 " + max + ".00 A，每档 0.05 A。";
                    return null;
                }
                config[PdKeys[i]] = (int)(amps * 1000);
            }
            for (int i = 0; i < DualKeys.Length; ++i)
            {
                int index = dualInputs[i].SelectedIndex;
                if (index < 0) return null;
                config[DualKeys[i]] = DualValues[index];
            }
            if (!sharedFields.IsEnabled)
                foreach (string key in new List<string>(config.Keys)) config[key] = chargeLast[key];
            for (int i = 0; i < AuxKeys.Length; ++i)
            {
                if (!auxInputs[i].IsEnabled) continue;
                if (!ChargeAmps(auxInputs[i], 0.6m, 3.25m, out amps))
                {
                    chargeState.Text = AuxNames[i] + " 请输入 0.60 至 3.25 A，每档 0.05 A。";
                    return null;
                }
                config[AuxKeys[i]] = (int)(amps * 20);
            }
            return config;
        }
        void SaveCharge()
        {
            if (!chargeAvailable || !link.IsOpen || chargeExpected != null) return;
            var config = ChargeRequest();
            if (config == null) return;
            Run(delegate
            {
                link.WriteJson(new Dictionary<string, object> { { "setChargeAdvanced", config } });
                chargeExpected = config;
                chargeSentAt = DateTime.UtcNow;
                chargeFields.IsEnabled = false;
                chargeState.Text = "正在保存…";
            });
        }
        static string ChargeResult(Dictionary<string, object> info)
        {
            if (info == null || !Json.Bool(info["available"])) return "未检测到可配置芯片";
            var labels = new[] { "等待应用", "请拔下负载", "芯片已确认", "应用失败，可重新保存", "已写入，等待重新协商" };
            int index = Json.Int(info["apply"]);
            return index >= 0 && index < labels.Length ? labels[index] : labels[0];
        }
        void ApplyCharge(Dictionary<string, object> data)
        {
            var config = data.ContainsKey("chargeAdvanced") ? Json.Map(data["chargeAdvanced"]) : null;
            chargeLast = config;
            bool supported = config != null && config.ContainsKey("pd20vMa");
            chargeAvailable = supported && Json.Bool(config["available"]);
            sharedFields.IsEnabled = chargeAvailable;
            sharedRead.Text = supported ? ChargeResult(config) : "";
            for (int i = 0; i < AuxNames.Length; ++i)
            {
                string name = AuxNames[i];
                var info = supported && config.ContainsKey(name) ? Json.Map(config[name]) : null;
                bool online = info != null && Json.Bool(info["available"]);
                bool preset = info != null && info.ContainsKey("presetOnly") && Json.Bool(info["presetOnly"]);
                auxInputs[i].IsEnabled = online || preset;
                chargeAvailable |= online || preset;
                var sample = data.ContainsKey(name) ? Json.Map(data[name]) : null;
                double limit = sample != null && sample.ContainsKey("L") ? Json.Num(sample["L"]) : -1;
                string actual = limit >= 0 ? "芯片限流 " + limit.ToString("0.00") + " A · " : "";
                string read = online ? "回读 " + Json.Int(info["readW"]) + " W · " : "";
                auxRead[i].Text = read + actual + (preset ? "仅保存预设，当前芯片未应用" : ChargeResult(info));
            }
            if (chargeExpected != null && chargeAvailable)
            {
                bool matches = true;
                foreach (var field in chargeExpected)
                    if (!config.ContainsKey(field.Key) || Json.Int(config[field.Key]) != Json.Int(field.Value))
                        matches = false;
                if (matches)
                {
                    chargeExpected = null;
                    chargeDirty = false;
                }
                else if (DateTime.UtcNow - chargeSentAt > TimeSpan.FromSeconds(6))
                {
                    chargeExpected = null;
                    chargeDirty = true;
                    chargeFields.IsEnabled = true;
                    chargeState.Text = "设备未确认保存，可以重试。";
                    return;
                }
            }
            chargeFields.IsEnabled = chargeAvailable && chargeExpected == null;
            if (!supported)
                chargeState.Text = "请连接支持分组限流的固件。";
            else if (!chargeAvailable)
                chargeState.Text = "等待检测充电芯片。";
            else if (chargeExpected == null && !chargeDirty)
            {
                SetChargeControls(config);
                chargeState.Text = "各组应用状态见对应端口。";
            }
        }
        Grid Weather()
        {
            var page = new StackPanel();
            page.Children.Add(Heading("天气", "默认按公网 IP 自适应，语言为中文。"));
            var card = Card();
            card.Margin = new Thickness(0, 18, 0, 0);
            card.Padding = new Thickness(20);
            var stack = new StackPanel();
            locationMode = new ComboBox { Height = 36, FontSize = 13, Width = 240, HorizontalAlignment = HorizontalAlignment.Left, Background = Palette.Well, Foreground = Palette.Ink, BorderThickness = new Thickness(0) };
            Chrome.ApplyCombo(locationMode);
            locationMode.Items.Add("自适应（公网 IP）");
            locationMode.Items.Add("自定义位置");
            locationMode.SelectedIndex = 0;
            stack.Children.Add(locationMode);
            city = new TextBox();
            lat = new TextBox();
            lon = new TextBox();
            zone = new TextBox();
            var grid = new Grid { Margin = new Thickness(0, 14, 0, 0) };
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(12) });
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(12) });
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            var cityBox = Labeled("城市", Field(city));
            var latBox = Labeled("纬度", Field(lat));
            var lonBox = Labeled("经度", Field(lon));
            Grid.SetColumn(latBox, 2);
            Grid.SetColumn(lonBox, 4);
            grid.Children.Add(cityBox);
            grid.Children.Add(latBox);
            grid.Children.Add(lonBox);
            stack.Children.Add(grid);
            stack.Children.Add(Labeled("时区", Field(zone)));
            var actions = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 14, 0, 0) };
            actions.Children.Add(Pill("保存位置", true, SaveLocation));
            actions.Children.Add(Pill("刷新天气", false, delegate { Run(delegate { link.WriteJson(new Dictionary<string, object> { { "refreshWeather", new Dictionary<string, object>() } }); }); }));
            stack.Children.Add(actions);
            card.Child = stack;
            page.Children.Add(card);
            weatherText = new TextBlock { Text = "等待设备连接。", FontSize = 15, Foreground = Palette.Ink, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(4, 16, 0, 0) };
            page.Children.Add(weatherText);
            var wrap = new Grid();
            wrap.Children.Add(page);
            return wrap;
        }
        readonly TextBox fanWatts = new TextBox(), fanSw = new TextBox(), fanEsp = new TextBox();
        TextBlock fanSummary, fanMessage, bootSummary, bootMessage;
        StackPanel hardwareFields;
        WrapPanel bootActions;
        bool syncingFan, fanDirty, uploading;
        int[] pendingFan;
        DateTime fanSent;

        Grid HardwarePage()
        {
            var page = new StackPanel { Margin = new Thickness(0, 0, 8, 12) };
            page.Children.Add(Heading("散热与开机", "任一阈值达到就启动风扇。测试结束自动回到温控。"));
            hardwareFields = new StackPanel { IsEnabled = false };
            page.Children.Add(hardwareFields);
            var box = Card();
            box.Margin = new Thickness(0, 14, 0, 12);
            box.Padding = new Thickness(18);
            var stack = new StackPanel();
            box.Child = stack;
            hardwareFields.Children.Add(box);
            fanSummary = ChargeNote("等待设备");
            fanSummary.FontSize = 15;
            fanSummary.Foreground = Palette.Ink;
            stack.Children.Add(fanSummary);
            var thresholds = new WrapPanel();
            var inputs = new[] { fanWatts, fanSw, fanEsp };
            var labels = new[] { "四口总功率（W）", "SW3566 芯温（°C）", "ESP32 芯温（°C）" };
            for (int i = 0; i < inputs.Length; ++i)
            {
                var entry = Labeled(labels[i], Field(inputs[i]));
                entry.Width = 150;
                entry.Margin = new Thickness(0, 6, 12, 0);
                inputs[i].TextChanged += delegate {
                    if (!syncingFan)
                    {
                        pendingFan = null;
                        fanDirty = true;
                        fanMessage.Text = "阈值尚未保存。";
                    }
                };
                thresholds.Children.Add(entry);
            }
            stack.Children.Add(thresholds);
            stack.Children.Add(ChargeNote("功率 10～270 W，温度 30～95°C。触发项回落 5 W 或 5°C 后延时 10 秒关停。继电器仅支持开关，无转速反馈。"));
            var row = new WrapPanel();
            row.Children.Add(Pill("保存阈值", true, SaveFan));
            row.Children.Add(Pill("测试 5 秒", false, delegate { Run(delegate { link.WriteJson(new { fanTest = true }); }); }));
            row.Children.Add(Pill("结束测试", false, delegate { Run(delegate { link.WriteJson(new { fanTest = false }); }); }));
            stack.Children.Add(row);
            fanMessage = ChargeNote("");
            stack.Children.Add(fanMessage);
            box = Card();
            box.Padding = new Thickness(18);
            stack = new StackPanel();
            box.Child = stack;
            hardwareFields.Children.Add(box);
            bootSummary = ChargeNote("开机动画");
            bootSummary.FontSize = 15;
            bootSummary.Foreground = Palette.Ink;
            stack.Children.Add(bootSummary);
            stack.Children.Add(ChargeNote("导入动态 GIF，等比缩放并居中补黑。原生 428 × 142，20 帧、2.4 秒，自动适配 160 KB 容量。"));
            bootActions = new WrapPanel();
            bootActions.Children.Add(Pill("导入 GIF", true, ImportBoot));
            bootActions.Children.Add(Pill("设备预览", false, delegate { Run(delegate { link.WriteJson(new { bootAnim = new { play = true } }); }); }));
            bootActions.Children.Add(Pill("恢复内置", false, delegate { Run(delegate { link.WriteJson(new { bootAnim = new { reset = true } }); }); }));
            stack.Children.Add(bootActions);
            bootMessage = ChargeNote("");
            stack.Children.Add(bootMessage);
            var wrap = new Grid();
            wrap.Children.Add(new ScrollViewer { Content = page, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });
            return wrap;
        }

        void SaveFan()
        {
            int watts, swC, espC;
            if (!int.TryParse(fanWatts.Text, out watts) || watts < 10 || watts > 270 ||
                !int.TryParse(fanSw.Text, out swC) || swC < 30 || swC > 95 ||
                !int.TryParse(fanEsp.Text, out espC) || espC < 30 || espC > 95)
            {
                fanMessage.Text = "请填写整数，功率 10～270 W，温度 30～95°C。";
                return;
            }
            Run(delegate {
                link.WriteJson(new { setFan = new { watts, swC, espC } });
                pendingFan = new[] { watts, swC, espC };
                fanSent = DateTime.UtcNow;
                fanMessage.Text = "等待设备确认…";
            });
        }

        void ImportBoot()
        {
            var dlg = new OpenFileDialog { Filter = "动态 GIF|*.gif", CheckFileExists = true };
            if (uploading || dlg.ShowDialog(this) != true) return;
            string path = dlg.FileName;
            uploading = true;
            IsEnabled = false;
            bootMessage.Text = "正在转换动画…";
            var worker = new Thread(delegate() {
                string result;
                try
                {
                    var clip = BootGif.Encode(path);
                    int last = -1;
                    link.UploadBoot(clip, delegate(int percent) {
                        if (last == percent) return;
                        last = percent;
                        Dispatcher.BeginInvoke(new Action(delegate { bootMessage.Text = "正在写入 " + percent + "%"; }));
                    });
                    result = "动画校验通过，已保存。";
                }
                catch (Exception ex) { result = "导入未确认，" + ex.Message; }
                Dispatcher.BeginInvoke(new Action(delegate {
                    uploading = false;
                    IsEnabled = true;
                    lastQuery = DateTime.MinValue;
                    bootMessage.Text = result;
                }));
            }) { IsBackground = true };
            worker.SetApartmentState(ApartmentState.STA);
            worker.Start();
        }

        static string Temperature(object value)
        {
            double t = Json.Num(value);
            return t < 0 ? "无读数" : t.ToString("0.#") + "°C";
        }
        void ApplyHardware(Dictionary<string, object> data)
        {
            hardwareFields.IsEnabled = data.ContainsKey("fan") && data.ContainsKey("bootAnim");
            if (!hardwareFields.IsEnabled)
            {
                fanSummary.Text = "请连接支持散热设置的固件。";
                bootSummary.Text = "开机动画不可用";
                return;
            }
            var f = Json.Map(data["fan"]);
            int mask = Json.Int(f["reason"]);
            var reasons = new List<string>();
            if ((mask & 1) != 0) reasons.Add("功率");
            if ((mask & 2) != 0) reasons.Add("SW3566");
            if ((mask & 4) != 0) reasons.Add("ESP32");
            if ((mask & 8) != 0) reasons.Add("延时散热");
            if ((mask & 16) != 0) reasons.Add("短时测试");
            fanSummary.Text = (Json.Bool(f["error"]) ? "继电器控制异常" : Json.Bool(f["on"]) ? "风扇已驱动" : "风扇待机")
                + "  " + String.Join(" / ", reasons) + "\n" + Json.Num(f["power"]).ToString("0.0") + " W    SW3566 "
                + Temperature(f["die"]) + "    ESP32 " + Temperature(f["esp"]);
            int w = Json.Int(f["watts"]), sw = Json.Int(f["swC"]), esp = Json.Int(f["espC"]);
            if (pendingFan != null && pendingFan[0] == w && pendingFan[1] == sw && pendingFan[2] == esp)
            {
                pendingFan = null;
                fanDirty = false;
                fanMessage.Text = "阈值已保存。";
            }
            else if (pendingFan != null && DateTime.UtcNow - fanSent > TimeSpan.FromSeconds(5))
            {
                pendingFan = null;
                fanMessage.Text = "保存未确认，请重试。";
            }
            if (!fanDirty)
            {
                syncingFan = true;
                fanWatts.Text = w.ToString();
                fanSw.Text = sw.ToString();
                fanEsp.Text = esp.ToString();
                syncingFan = false;
            }
            var b = Json.Map(data["bootAnim"]);
            bootSummary.Text = "开机动画  ·  " + (Json.Bool(b["custom"]) ? "自定义 GIF" : "内置流光")
                + (Json.Bool(b["playing"]) ? "  ·  播放中" : "");
            bool native = b.ContainsKey("width") && Json.Int(b["width"]) == 428;
            bootActions.IsEnabled = native && Json.Bool(b["storage"]) && !Json.Bool(b["playing"]);
            if (!native) bootMessage.Text = "原生分辨率动画需要 .35 或以上固件。";
            if (!Json.Bool(b["storage"])) bootMessage.Text = "自定义动画存储区不可用。";
        }

        Grid ScreenPage()
        {
            var page = new StackPanel();
            page.Children.Add(Heading("屏幕", "选择设备现在显示的页面。"));
            var pagesRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 18, 0, 0) };
            pagesRow.Children.Add(Pill("自动轮播", false, delegate { Page(0); }));
            pagesRow.Children.Add(Pill("时钟", false, delegate { Page(2); }));
            pagesRow.Children.Add(Pill("天气", false, delegate { Page(3); }));
            pagesRow.Children.Add(Pill("充电", false, delegate { Page(1); }));
            page.Children.Add(pagesRow);
            var card = Card();
            card.Margin = new Thickness(0, 18, 0, 0);
            card.Padding = new Thickness(22);
            var stack = new StackPanel();
            stack.Children.Add(new TextBlock { Text = "维护", FontSize = 20, FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink });
            stack.Children.Add(new TextBlock { Text = "停止应用会在重启间隙抓住设备，方便串口保持连接。恢复运行会重新启动 Wi-Fi 和天气。", FontSize = 13, Foreground = Palette.Muted, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 6, 0, 14) });
            var actions = new StackPanel { Orientation = Orientation.Horizontal };
            actions.Children.Add(Pill("停止应用", false, StopApp));
            actions.Children.Add(Pill("恢复运行", true, RunApp));
            stack.Children.Add(actions);
            card.Child = stack;
            page.Children.Add(card);
            var wrap = new Grid();
            wrap.Children.Add(page);
            return wrap;
        }
        void Page(int value)
        {
            Run(delegate { link.WriteJson(new Dictionary<string, object> { { "setPage", new Dictionary<string, object> { { "value", value } } } }); });
        }
        void ToggleConnect()
        {
            Run(delegate
            {
                if (link.IsOpen)
                {
                    userPaused = true;
                    link.Close();
                    connectLabel.Text = "连接";
                    heroTitle.Text = "未连接";
                    heroDetail.Text = "已断开。再按连接，或重新插上 USB。";
                    heroDot.Fill = Palette.Hair;
                    Note("已断开 USB。", "");
                    return;
                }
                userPaused = false;
                reopenAfter = DateTime.MinValue;
                ProbeUsb(true);
            });
        }
        static string FindEspPort(out string label)
        {
            label = "未检测到 USB 设备";
            try
            {
                using (var key = Registry.LocalMachine.OpenSubKey(@"SYSTEM\CurrentControlSet\Enum\USB\VID_303A&PID_1001&MI_00"))
                {
                    if (key == null) return null;
                    foreach (var inst in key.GetSubKeyNames())
                    {
                        using (var param = key.OpenSubKey(inst + "\\Device Parameters"))
                        {
                            var port = param == null ? null : param.GetValue("PortName") as string;
                            if (string.IsNullOrEmpty(port) || port.IndexOf("COM", StringComparison.Ordinal) != 0) continue;
                            var live = false;
                            foreach (var name in SerialPort.GetPortNames())
                            {
                                if (string.Equals(name, port, StringComparison.OrdinalIgnoreCase)) { live = true; break; }
                            }
                            if (!live) continue;
                            label = "Espressif USB  ·  " + port;
                            return port;
                        }
                    }
                }
            }
            catch { }
            return null;
        }
        void ProbeUsb(bool force)
        {
            if (!force && DateTime.UtcNow < nextUsbProbe) return;
            nextUsbProbe = DateTime.UtcNow.AddSeconds(1);
            string label;
            var found = FindEspPort(out label);
            if (usbHint != null) usbHint.Text = label;
            if (string.IsNullOrEmpty(found))
            {
                usbPort = "";
                if (link.IsOpen)
                {
                    link.Close();
                    connectLabel.Text = "连接";
                    heroTitle.Text = "未连接";
                    heroDetail.Text = "把设备的 USB 插上后会自动连接。";
                    heroDot.Fill = Palette.Hair;
                }
                if (force) throw new InvalidOperationException("没有检测到 Espressif USB。请确认数据线插在电脑口。");
                return;
            }
            usbPort = found;
            if (link.IsOpen || userPaused || DateTime.UtcNow < reopenAfter) return;
            link.Open(found);
            connectLabel.Text = "断开";
            heroTitle.Text = "正在读取";
            heroDetail.Text = label;
            heroDot.Fill = Palette.Green;
            lastQuery = DateTime.MinValue;
        }
        void SaveWifi()
        {
            Run(delegate
            {
                if (string.IsNullOrEmpty(ssid.Text)) throw new InvalidOperationException("请填写 Wi-Fi 名称。");
                var typed = showPassword ? revealed.Text : secret.Password;
                var send = typed;
                var message = "已保存。设备最多记住 5 个 Wi-Fi，并自动连接信号最好的一个。";
                if (string.IsNullOrEmpty(typed))
                {
                    if (firmwareKeepsPassword) { send = ""; message = "密码留空，设备将使用这个名称已经记住的密码。"; }
                    else if (!string.IsNullOrEmpty(savedPassword)) { send = savedPassword; message = "密码留空，已沿用本窗口刚才保存的密码。"; }
                    else throw new InvalidOperationException("请填写 Wi-Fi 密码。设备确认支持留空沿用原密码之后，再次保存才可以不填。");
                }
                else
                {
                    if (typed.Length < 8) throw new InvalidOperationException("新密码至少 8 位。留空才会沿用原来的密码。");
                    savedPassword = typed;
                }
                link.WriteJson(new Dictionary<string, object> { { "setWiFi", new Dictionary<string, object> { { "ssid", ssid.Text }, { "psw", send } } } });
                secret.Password = "";
                revealed.Text = "";
                Note(message, "good");
            });
        }
        void SaveLocation()
        {
            Run(delegate
            {
                if (locationMode.SelectedIndex == 0)
                {
                    link.WriteJson(new Dictionary<string, object> { { "setLocation", new Dictionary<string, object> { { "mode", "auto" } } } });
                    Note("已改为按公网 IP 自适应定位。", "good");
                    return;
                }
                if (string.IsNullOrEmpty(city.Text.Trim())) throw new InvalidOperationException("自定义位置请填写城市。经纬度可留空，由设备查询。");
                var body = new Dictionary<string, object> { { "mode", "custom" }, { "city", city.Text.Trim() } };
                if (lat.Text.Trim().Length > 0 || lon.Text.Trim().Length > 0 || zone.Text.Trim().Length > 0)
                {
                    double latitude, longitude;
                    if (!double.TryParse(lat.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out latitude) || !double.TryParse(lon.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out longitude))
                        throw new InvalidOperationException("纬度和经度必须是数字，或全部留空让设备按城市查询。");
                    if (string.IsNullOrEmpty(zone.Text.Trim())) throw new InvalidOperationException("填写了经纬度时，请同时填写时区，例如 Asia/Shanghai。");
                    body["latitude"] = latitude;
                    body["longitude"] = longitude;
                    body["timezone"] = zone.Text.Trim();
                }
                link.WriteJson(new Dictionary<string, object> { { "setLocation", body } });
                Note("已发送自定义位置。", "good");
            });
        }
        void TogglePassword()
        {
            showPassword = !showPassword;
            if (showPassword)
            {
                revealed.Text = secret.Password;
                revealed.Visibility = Visibility.Visible;
                secret.Visibility = Visibility.Collapsed;
            }
            else
            {
                secret.Password = revealed.Text;
                secret.Visibility = Visibility.Visible;
                revealed.Visibility = Visibility.Collapsed;
            }
        }
        void OpenWeb()
        {
            var url = string.IsNullOrEmpty(deviceIp) ? "http://192.168.4.1/" : "http://" + deviceIp + "/";
            Process.Start(url);
        }
        void StopApp()
        {
            Run(delegate
            {
                var name = usbPort;
                if (string.IsNullOrEmpty(name)) throw new InvalidOperationException("没有检测到 USB 设备。");
                Mouse.OverrideCursor = Cursors.Wait;
                try
                {
                    link.Close();
                    if (!link.Capture(name, "STOP")) throw new InvalidOperationException("没有在重启间隙抓住设备。请确认 USB 还插着，再按一次。");
                    Note("已在重启间隙停住应用。Wi-Fi 不会再启动。", "good");
                }
                finally { Mouse.OverrideCursor = null; }
                ToggleConnect();
            });
        }
        void RunApp()
        {
            Run(delegate
            {
                link.WriteJson(new Dictionary<string, object> { { "runApp", new Dictionary<string, object>() } });
                Note("已发送恢复运行，设备正在重启。", "good");
            });
        }
        static string ReplyBody(string line)
        {
            var start = line.IndexOf("HS_REPLY:", StringComparison.Ordinal);
            if (start < 0) return null;
            var text = line.Substring(start + 9);
            var at = text.IndexOf('{');
            if (at < 0) return null;
            var depth = 0;
            var inside = false;
            var esc = false;
            for (var i = at; i < text.Length; i++)
            {
                var c = text[i];
                if (inside)
                {
                    if (esc) esc = false;
                    else if (c == '\\') esc = true;
                    else if (c == '"') inside = false;
                    continue;
                }
                if (c == '"') inside = true;
                else if (c == '{') depth++;
                else if (c == '}')
                {
                    depth--;
                    if (depth == 0) return text.Substring(at, i - at + 1);
                }
            }
            return null;
        }
        void Tick(object sender, EventArgs e)
        {
            if (uploading) return;
            WatchAlert();
            try { ProbeUsb(false); }
            catch (Exception ex) { Note(ex.Message, "bad"); return; }
            if (!link.IsOpen)
            {
                hardwareFields.IsEnabled = false;
                fanSummary.Text = "USB 已断开";
                bootSummary.Text = "等待设备";
                ChargeDiagnosticsDisconnected();
                if (chargeAvailable || chargeExpected != null)
                {
                    if (chargeExpected != null) chargeDirty = true;
                    chargeExpected = null;
                    chargeAvailable = false;
                    chargeFields.IsEnabled = false;
                    chargeState.Text = "USB 已断开。";
                }
                return;
            }
            try
            {
                foreach (var line in link.ReadLines())
                {
                    if (line.Contains("Wi-Fi disconnected reason"))
                    {
                        var at = line.LastIndexOf(' ');
                        int reason;
                        if (at >= 0 && int.TryParse(line.Substring(at + 1), out reason))
                        {
                            logFail = Reason(reason);
                            Note(logFail, "bad");
                        }
                    }
                    if (line.IndexOf("HS_REPLY:", StringComparison.Ordinal) < 0) continue;
                    var body = ReplyBody(line);
                    if (body == null)
                    {
                        Note("状态包不完整，这一包已跳过。", "bad");
                        continue;
                    }
                    try
                    {
                        Apply(Json.Parse(body));
                        if (note.Text.StartsWith("状态解析失败") || note.Text.StartsWith("状态包不完整")) Note("", "");
                    }
                    catch { Note("状态解析失败，这一包已跳过。", "bad"); }
                }
                if ((DateTime.UtcNow - lastQuery).TotalSeconds >= 1)
                {
                    link.WriteJson(new Dictionary<string, object> { { "getStatus", new Dictionary<string, object>() } });
                    lastQuery = DateTime.UtcNow;
                }
            }
            catch (Exception ex)
            {
                link.Close();
                ChargeDiagnosticsDisconnected();
                reopenAfter = DateTime.UtcNow.AddSeconds(2);
                connectLabel.Text = "连接";
                heroTitle.Text = "通信中断";
                heroDetail.Text = ex.Message;
                heroDot.Fill = Palette.Red;
            }
        }
        void WatchAlert()
        {
            var path = IoPath.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "HoloStation", "alert.json");
            if (!File.Exists(path)) return;
            string text;
            try { text = File.ReadAllText(path); } catch { return; }
            if (text == alertSeen) return;
            alertSeen = text;
            Dictionary<string, object> alert;
            try { alert = Json.Parse(text); } catch { return; }
            var mode = Json.Str(alert, "mode");
            var source = Json.Str(alert, "source");
            if (string.IsNullOrEmpty(source)) source = "cursor";
            var name = source == "codex" ? "Codex" : "Cursor";
            if (mode == "confirm")
            {
                alertTitle.Text = "需要确认";
                alertTitle.Foreground = Palette.Orange;
                alertBody.Text = name + " 正在等你。打开对应软件即可继续。";
                if (tipsOn) ShowNotice(mode, source);
            }
            else if (mode == "done")
            {
                alertTitle.Text = "已经完成";
                alertTitle.Foreground = Palette.Green;
                alertBody.Text = name + " 这一轮做完了。";
                if (tipsOn) ShowNotice(mode, source);
            }
            else
            {
                alertTitle.Text = "空闲";
                alertTitle.Foreground = Palette.Ink;
                alertBody.Text = tipsOn ? "打开后，电脑右下角会弹出，设备屏幕显示同样的文字。" : "提示已关闭。";
                if (notice != null)
                {
                    var old = notice;
                    notice = null;
                    old.Close();
                    SendAlert("off", source);
                }
            }
        }
        void TipsChanged()
        {
            if (tipsSync) return;
            tipsOn = tipsBox.IsChecked == true;
            if (!tipsOn && notice != null)
            {
                var old = notice;
                notice = null;
                old.Close();
                SendAlert("off", "cursor");
            }
            Run(delegate
            {
                link.WriteJson(new Dictionary<string, object> { { "setTips", new Dictionary<string, object> { { "value", tipsOn ? 1 : 0 } } } });
                Note(tipsOn ? "设备屏幕会显示确认和完成。" : "已关闭 AI 提示。", "good");
            });
        }
        void SendAlert(string mode, string source)
        {
            if (!link.IsOpen) return;
            try
            {
                link.WriteJson(new Dictionary<string, object> { { "setAlert", new Dictionary<string, object> { { "mode", mode }, { "source", string.IsNullOrEmpty(source) ? "cursor" : source } } } });
            }
            catch { }
        }
        void ShowNotice(string mode, string source)
        {
            if (!tipsOn) return;
            if (notice != null)
            {
                var old = notice;
                notice = null;
                old.Close();
            }
            SendAlert(mode, source);
            notice = new NoticeWindow(pump, mode, source);
            notice.Closed += delegate
            {
                if (notice == null) return;
                notice = null;
                SendAlert("off", source);
            };
            notice.Show();
        }
        void DrawCurve()
        {
            if (curveHost == null) return;
            curveHost.Children.Clear();
            var width = curveHost.ActualWidth;
            if (width < 20) width = 680;
            var height = curveHost.ActualHeight > 20 ? curveHost.ActualHeight : 150;
            var max = 5.0;
            foreach (var row in curve)
                foreach (var value in row)
                    if (value > max) max = value;
            var c2 = new SolidColorBrush(Color.FromRgb(138, 180, 255));
            c2.Freeze();
            var strokes = new Brush[] { Palette.Blue, Palette.Green, Palette.Orange, c2, Palette.Red };
            for (var series = 0; series < strokes.Length; series++)
            {
                var line = new Polyline { Stroke = strokes[series], StrokeThickness = series == 0 ? 2.2 : 1.4 };
                for (var i = 0; i < curve.Count; i++)
                {
                    var x = curve.Count < 2 ? 8 : 8 + i * (width - 16) / (curve.Count - 1);
                    var y = height - 12 - curve[i][series] / max * (height - 24);
                    line.Points.Add(new Point(x, y));
                }
                curveHost.Children.Add(line);
            }
        }
        void Apply(Dictionary<string, object> data)
        {
            if (data.ContainsKey("wifiReason")) firmwareKeepsPassword = true;
            if (data.ContainsKey("error"))
            {
                if (chargeExpected != null)
                {
                    chargeExpected = null;
                    chargeDirty = true;
                    chargeFields.IsEnabled = chargeAvailable;
                    chargeState.Text = "设备未保存充电设置（" + Json.Str(data, "error") + "）。";
                }
                Note("设备返回：" + Explain(Json.Str(data, "error")), "bad");
                return;
            }
            if (!data.ContainsKey("config")) return;
            if (note.Text == "设备返回：out of memory" || note.Text == "设备返回：status unavailable")
                Note("", "");
            try
            {
                // 仅保存完整的诊断快照，指令应答和临时错误不能覆盖最近一次有效读数。
                var snapshot = new Dictionary<string, object>();
                foreach (var key in new[] { "config", "ip", "wifiReason", "wifiRssi", "wifiSignal", "wifiChannel", "wifiBandwidthMHz",
                    "wifiTxMaxDbm", "wifiPowerSave", "wifiDisconnects", "wifiLastReason", "freeHeap", "minHeap",
                    "largestHeap", "minStack", "C1", "A1", "C2", "A2", "chargeAdvanced", "chargeDiagnostics", "fan" })
                {
                    object item;
                    if (data.TryGetValue(key, out item)) snapshot[key] = item;
                }
                File.WriteAllText(IoPath.Combine(AppDomain.CurrentDomain.BaseDirectory, "HoloStation_last_status.json"),
                    Json.Stringify(snapshot), new UTF8Encoding(false));
            }
            catch (Exception ex) { Debug.WriteLine(ex.Message); }
            ApplyHardware(data);
            ApplyCharge(data);
            ApplyChargeDiagnostics(data);
            deviceIp = Json.Str(data, "ip");
            pump.SetIp(deviceIp);
            var config = Json.Map(data.ContainsKey("config") ? data["config"] : null);
            var wifiState = config == null ? 0 : Json.Int(config.ContainsKey("wifiState") ? config["wifiState"] : null);
            var version = config == null ? "" : Json.Str(config, "Ver");
            var fail = Json.Str(data, "wifiFail");
            if (string.IsNullOrEmpty(fail) && wifiState != 2 && data.ContainsKey("wifiReason")) fail = Reason(Json.Int(data["wifiReason"]));
            if (string.IsNullOrEmpty(fail) && wifiState != 2) fail = logFail;
            var ssidText = Json.Str(data, "ssid");
            if (string.IsNullOrEmpty(ssidText)) ssidText = "未连接网络";
            var held = data.ContainsKey("appHeld") && Json.Bool(data["appHeld"]);
            if (held)
            {
                heroTitle.Text = "应用已停止";
                heroDetail.Text = version + "  ·  Wi-Fi 不会启动，需要时在屏幕页恢复运行。";
                heroDot.Fill = Palette.Orange;
            }
            else if (wifiState == 2)
            {
                var signal = data.ContainsKey("wifiSignal") ? "  ·  " + Json.Int(data["wifiSignal"]) + "%  " + Json.Int(data["wifiRssi"]) + " dBm" : "";
                heroTitle.Text = "已连接";
                heroDetail.Text = ssidText + "  ·  " + deviceIp + signal + "  ·  " + version;
                heroDot.Fill = Palette.Green;
            }
            else
            {
                heroTitle.Text = "未联网";
                heroDetail.Text = ssidText + "  ·  " + (string.IsNullOrEmpty(fail) ? "还没有拿到 IP" : fail);
                heroDot.Fill = Palette.Hair;
            }
            var ap = Json.Str(data, "apSsid");
            if (!string.IsNullOrEmpty(ap)) heroDetail.Text += "\n热点 " + ap + "  ·  http://192.168.4.1/";
            foreach (var name in new[] { "C1", "A1", "C2", "A2" })
            {
                var port = Json.Map(data.ContainsKey(name) ? data[name] : null);
                var proto = Json.Str(port, "S");
                var limit = port != null && port.ContainsKey("L") ? Json.Num(port["L"]) : -1;
                var limitText = limit >= 0 ? "  ·  限流 " + limit.ToString("0.00") + " A" : "";
                if (port != null && port.ContainsKey("valid") && Json.Bool(port["valid"]))
                {
                    var volts = Json.Num(port.ContainsKey("V") ? port["V"] : null);
                    var amps = Json.Num(port.ContainsKey("I") ? port["I"] : null);
                    var wattsNow = Json.Num(port.ContainsKey("P") ? port["P"] : null);
                    var cap = limit >= 0 && volts > 1 ? volts * limit : -1;
                    watts[name].Text = cap >= 0 ? wattsNow.ToString("0.0") + " / " + cap.ToString("0.0") + " W" : wattsNow.ToString("0.0") + " W";
                    subs[name].Text = volts.ToString("0.0") + " V  ·  " + amps.ToString("0.00") + (limit >= 0 ? " / " + limit.ToString("0.00") : "") + " A" + (proto.Length > 0 ? "  ·  " + proto : "");
                }
                else
                {
                    watts[name].Text = "--";
                    subs[name].Text = (proto.Length > 0 ? proto : "未检测") + limitText;
                }
            }
            var sample = new double[5];
            foreach (var name in new[] { "C1", "A1", "C2", "A2" })
            {
                var port = Json.Map(data.ContainsKey(name) ? data[name] : null);
                var wattsNow = port != null && port.ContainsKey("valid") && Json.Bool(port["valid"]) ? Json.Num(port.ContainsKey("P") ? port["P"] : null) : 0;
                var index = name == "C1" ? 1 : name == "A1" ? 2 : name == "C2" ? 3 : 4;
                sample[index] = wattsNow;
                sample[0] += wattsNow;
            }
            curve.Add(sample);
            if (curve.Count > 180) curve.RemoveAt(0);
            DrawCurve();
            if (tipsBox != null && config != null)
            {
                var on = !config.ContainsKey("tips") || Json.Int(config["tips"]) != 0;
                if (tipsBox.IsChecked != on)
                {
                    tipsSync = true;
                    tipsBox.IsChecked = on;
                    tipsSync = false;
                }
                tipsOn = on;
                if (!tipsOn && notice != null)
                {
                    var old = notice;
                    notice = null;
                    old.Close();
                }
            }
            var weather = Json.Map(data.ContainsKey("weather") ? data["weather"] : null);
            if (weather != null)
            {
                var mode = Json.Str(weather, "mode");
                if (string.IsNullOrEmpty(mode) && weather.ContainsKey("autoLocation") && Json.Bool(weather["autoLocation"])) mode = "auto";
                if (!locationMode.IsKeyboardFocusWithin)
                    locationMode.SelectedIndex = mode == "custom" ? 1 : 0;
                var cityName = Json.Str(weather, "city");
                if (!city.IsKeyboardFocusWithin && cityName.Length > 0 && cityName != "IP定位") city.Text = cityName;
                if (!zone.IsKeyboardFocusWithin && Json.Str(weather, "timezone").Length > 0) zone.Text = Json.Str(weather, "timezone");
                if (!lat.IsKeyboardFocusWithin && weather.ContainsKey("latitude")) lat.Text = Convert.ToString(weather["latitude"], CultureInfo.InvariantCulture);
                if (!lon.IsKeyboardFocusWithin && weather.ContainsKey("longitude")) lon.Text = Convert.ToString(weather["longitude"], CultureInfo.InvariantCulture);
                var place = mode == "custom" ? "自定义" : "自适应";
                if (weather.ContainsKey("valid") && Json.Bool(weather["valid"]))
                {
                    var suffix = weather.ContainsKey("stale") && Json.Bool(weather["stale"]) ? "  ·  缓存" : "";
                    weatherText.Text = place + "  ·  " + cityName + "\n" + Json.Num(weather.ContainsKey("temperature") ? weather["temperature"] : null).ToString("0.0") + " °C  ·  " + Json.Str(weather, "condition") + "  ·  湿度 " + Json.Int(weather.ContainsKey("humidity") ? weather["humidity"] : null) + "%" + suffix;
                }
                else weatherText.Text = "本地天气（" + place + "）还在定位和校时，首次大约一分钟。";
            }
            if (!string.IsNullOrEmpty(fail) && wifiState != 2) Note(fail, "bad");
            var scan = new Dictionary<string, Dictionary<string, object>>();
            if (data.ContainsKey("wifiScan"))
                foreach (var item in Json.Items(data["wifiScan"]))
                {
                    var map = Json.Map(item);
                    var key = Json.Str(map, "ssid");
                    if (key.Length > 0) scan[key] = map;
                }
            var savedRows = new List<Row>();
            if (data.ContainsKey("wifiSaved"))
                foreach (var item in Json.Items(data["wifiSaved"]))
                {
                    var key = Convert.ToString(item);
                    if (string.IsNullOrEmpty(key)) continue;
                    Dictionary<string, object> hit;
                    var meta = "";
                    if (scan.TryGetValue(key, out hit)) meta = Json.Int(hit["signal"]) + "%   " + Json.Int(hit["rssi"]) + " dBm";
                    savedRows.Add(new Row { Key = key, Title = key, Meta = meta });
                }
            var nearRows = new List<Row>();
            foreach (var pair in scan)
            {
                var open = pair.Value.ContainsKey("open") && Json.Bool(pair.Value["open"]) ? "开放" : "";
                nearRows.Add(new Row { Key = pair.Key, Title = pair.Key, Meta = Json.Int(pair.Value["signal"]) + "%   " + Json.Int(pair.Value["rssi"]) + " dBm  " + open });
            }
            saved.SetItems(savedRows);
            nearby.SetItems(nearRows);
            bool hasBle = !data.ContainsKey("bleEnabled") || Json.Bool(data["bleEnabled"]);
            bleScan.Visibility = bleGroup.Visibility = hasBle ? Visibility.Visible : Visibility.Collapsed;
            var bleRows = new List<Row>();
            if (data.ContainsKey("bleScan"))
                foreach (var item in Json.Items(data["bleScan"]))
                {
                    var map = Json.Map(item);
                    var addr = Json.Str(map, "addr");
                    var label = Json.Str(map, "name");
                    if (label.Length == 0) label = addr;
                    bleRows.Add(new Row { Key = addr, Title = label, Meta = Json.Int(map.ContainsKey("signal") ? map["signal"] : null) + "%   " + Json.Int(map.ContainsKey("rssi") ? map["rssi"] : null) + " dBm" });
                }
            ble.SetItems(bleRows);
        }
        void ShowPage(string key)
        {
            foreach (var pair in pages) pair.Value.Visibility = pair.Key == key ? Visibility.Visible : Visibility.Collapsed;
            foreach (var item in nav)
            {
                var on = (string)item.Tag == (key == "charge" ? "wifi" : key);
                item.Background = on ? Palette.Pick : Brushes.Transparent;
                item.Effect = on ? new DropShadowEffect { BlurRadius = 12, ShadowDepth = 1, Opacity = 0.08, Direction = 270, Color = Colors.Black } : null;
            }
        }
        void Run(Action action)
        {
            try { action(); }
            catch (Exception ex) { Note(ex.Message, "bad"); }
        }
        void Note(string text, string kind)
        {
            note.Text = text;
            note.Foreground = kind == "bad" ? Palette.Red : kind == "good" ? Palette.Green : Palette.Muted;
        }
        static string Explain(string name)
        {
            if (name == "ESP_ERR_NOT_FOUND") return "这个 Wi-Fi 还没有保存过密码。请填写至少 8 位；开放网络可以留空。";
            if (name == "ESP_ERR_INVALID_ARG") return "参数无效。Wi-Fi 名称 1-32 字；新密码至少 8 位。自定义位置需要城市。";
            if (name == "ESP_ERR_INVALID_STATE") return "设备正忙，或天气服务还没启动。";
            if (name == "ESP_ERR_TIMEOUT") return "扫描超时，请再试一次。";
            if (name == "ESP_ERR_NOT_SUPPORTED") return "当前固件还不认识这条命令，需要烧录这次更新。";
            return name;
        }
        static string Reason(int reason)
        {
            if (reason == 15 || reason == 204) return "Wi-Fi 握手超时，请检查信号和加密设置";
            if (reason == 201) return "找不到这个 Wi-Fi，请确认名称和 2.4 GHz";
            if (reason == 202 || reason == 23) return "认证失败，请核对密码";
            if (reason == 203) return "已找到热点，但关联失败";
            if (reason == 200) return "信号中断，路由器无响应";
            if (reason == 2) return "认证超时";
            if (reason == 8) return "路由器主动断开了连接";
            if (reason == 0) return "";
            return "联网失败，原因码 " + reason;
        }
        Grid Page(string key, UIElement child)
        {
            var grid = child as Grid ?? new Grid();
            if (!ReferenceEquals(grid, child)) grid.Children.Add(child);
            pages[key] = grid;
            return grid;
        }
        Border Nav(string text, string key)
        {
            var label = new TextBlock { Text = text, FontSize = 13, Foreground = Palette.Ink, VerticalAlignment = VerticalAlignment.Center };
            var item = new Border { CornerRadius = new CornerRadius(10), Padding = new Thickness(14, 0, 14, 0), Height = 36, Margin = new Thickness(0, 2, 0, 2), Cursor = Cursors.Hand, Child = label, Tag = key, Background = Brushes.Transparent };
            item.MouseEnter += delegate { if ((string)item.Tag != CurrentPage()) item.Background = Palette.Well; };
            item.MouseLeave += delegate { if ((string)item.Tag != CurrentPage()) item.Background = Brushes.Transparent; };
            item.MouseLeftButtonUp += delegate { ShowPage(key); };
            nav.Add(item);
            return item;
        }
        string CurrentPage()
        {
            foreach (var pair in pages) if (pair.Value.Visibility == Visibility.Visible) return pair.Key;
            return "";
        }
        static Border Card()
        {
            return new Border
            {
                Background = Palette.Card,
                BorderBrush = Palette.Hair,
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(16),
                SnapsToDevicePixels = true,
                Effect = new DropShadowEffect { BlurRadius = 30, ShadowDepth = 0, Opacity = 0.06, Color = Colors.Black, RenderingBias = RenderingBias.Quality }
            };
        }
        static StackPanel Heading(string title, string subtitle)
        {
            var stack = new StackPanel();
            stack.Children.Add(new TextBlock { Text = title, FontSize = 30, FontWeight = FontWeights.SemiBold, Foreground = Palette.Ink });
            stack.Children.Add(new TextBlock { Text = subtitle, FontSize = 13, Foreground = Palette.Muted, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 4, 0, 0) });
            return stack;
        }
        static StackPanel Labeled(string caption, UIElement field)
        {
            var stack = new StackPanel { Margin = new Thickness(0, 8, 0, 0) };
            stack.Children.Add(new TextBlock { Text = caption, FontSize = 12, Foreground = Palette.Muted, Margin = new Thickness(2, 0, 0, 6) });
            stack.Children.Add(field);
            return stack;
        }
        static Border Field(TextBox box)
        {
            box.BorderThickness = new Thickness(0);
            box.Background = Brushes.Transparent;
            box.FontSize = 14;
            box.Foreground = Palette.Ink;
            box.CaretBrush = Palette.Ink;
            box.VerticalAlignment = VerticalAlignment.Center;
            return FieldHost(box);
        }
        static Border FieldHost(UIElement child)
        {
            return new Border { Background = Palette.Well, BorderBrush = Palette.Hair, BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(10), Padding = new Thickness(12, 6, 12, 6), Height = 40, Child = child };
        }
        static Border Pill(string text, bool primary, Action click)
        {
            var label = new TextBlock { Text = text, FontSize = 13, FontWeight = FontWeights.Medium, Foreground = primary ? Palette.On : Palette.Ink, HorizontalAlignment = HorizontalAlignment.Center };
            var pill = new Border
            {
                Background = primary ? Palette.Blue : Palette.Well,
                BorderBrush = primary ? null : Palette.Hair,
                BorderThickness = new Thickness(primary ? 0 : 1),
                CornerRadius = new CornerRadius(16),
                Padding = new Thickness(16, 8, 16, 8),
                Margin = new Thickness(0, 0, 8, 0),
                Cursor = Cursors.Hand,
                HorizontalAlignment = HorizontalAlignment.Left,
                Child = label
            };
            pill.MouseEnter += delegate { pill.Background = primary ? Palette.BlueHot : Palette.Well; };
            pill.MouseLeave += delegate { pill.Background = primary ? Palette.Blue : Palette.Well; };
            pill.MouseLeftButtonUp += delegate { click(); };
            return pill;
        }
        static SolidColorBrush ColorBrush(byte r, byte g, byte b, byte a)
        {
            var brush = new SolidColorBrush(Color.FromArgb(a, r, g, b));
            brush.Freeze();
            return brush;
        }
        protected override void OnSourceInitialized(EventArgs e)
        {
            base.OnSourceInitialized(e);
            Chrome.Shadow(this);
        }
    }

    static class Chrome
    {
        const string ComboXaml =
            "<ControlTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='ComboBox'>" +
            "<Grid>" +
            "<ToggleButton Focusable='False' ClickMode='Press' IsChecked='{Binding IsDropDownOpen, RelativeSource={RelativeSource TemplatedParent}, Mode=TwoWay}'>" +
            "<ToggleButton.Template><ControlTemplate TargetType='ToggleButton'>" +
            "<Border Background='{TemplateBinding Background}' CornerRadius='10' Height='36'>" +
            "<Grid><Grid.ColumnDefinitions><ColumnDefinition/><ColumnDefinition Width='32'/></Grid.ColumnDefinitions>" +
            "<ContentPresenter Margin='14,0,0,0' VerticalAlignment='Center' HorizontalAlignment='Left' TextBlock.Foreground='{TemplateBinding Foreground}' " +
            "Content='{Binding SelectionBoxItem, RelativeSource={RelativeSource AncestorType=ComboBox}}'/>" +
            "<Path Grid.Column='1' Data='M 1,1 L 5,5 L 9,1' Stroke='#86868B' StrokeThickness='1.4' StrokeStartLineCap='Round' StrokeEndLineCap='Round' StrokeLineJoin='Round' HorizontalAlignment='Center' VerticalAlignment='Center'/>" +
            "</Grid></Border></ControlTemplate></ToggleButton.Template></ToggleButton>" +
            "<Popup Placement='Bottom' AllowsTransparency='True' Focusable='False' PopupAnimation='Fade' IsOpen='{TemplateBinding IsDropDownOpen}'>" +
            "<Border Background='#111C29' BorderBrush='#26384B' BorderThickness='1' CornerRadius='12' Padding='4' Margin='0,6,0,0' MinWidth='{Binding ActualWidth, RelativeSource={RelativeSource TemplatedParent}}'>" +
            "<Border.Effect><DropShadowEffect BlurRadius='24' ShadowDepth='6' Opacity='0.16'/></Border.Effect>" +
            "<ScrollViewer MaxHeight='240'><ItemsPresenter/></ScrollViewer>" +
            "</Border></Popup></Grid></ControlTemplate>";
        const string ItemXaml =
            "<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='ComboBoxItem'>" +
            "<Setter Property='FontSize' Value='13'/><Setter Property='Foreground' Value='#ECF4FC'/>" +
            "<Setter Property='Template'><Setter.Value><ControlTemplate TargetType='ComboBoxItem'>" +
            "<Border x:Name='Bd' Background='Transparent' CornerRadius='8' Padding='12,8'>" +
            "<ContentPresenter/></Border>" +
            "<ControlTemplate.Triggers><Trigger Property='IsHighlighted' Value='True'>" +
            "<Setter TargetName='Bd' Property='Background' Value='#173544'/></Trigger>" +
            "<Trigger Property='IsSelected' Value='True'><Setter TargetName='Bd' Property='Background' Value='#173544'/></Trigger>" +
            "</ControlTemplate.Triggers></ControlTemplate></Setter.Value></Setter></Style>";
        static readonly ControlTemplate ComboTemplate = (ControlTemplate)XamlReader.Parse(ComboXaml);
        static readonly Style ComboItem = (Style)XamlReader.Parse(ItemXaml);
        public static void ApplyCombo(ComboBox box)
        {
            box.Template = ComboTemplate;
            box.ItemContainerStyle = ComboItem;
            box.FontFamily = Palette.Face;
        }
        public static void Shadow(Window window)
        {
            var hwnd = new WindowInteropHelper(window).Handle;
            int policy = 2;
            DwmSetWindowAttribute(hwnd, 2, ref policy, 4);
        }
        [DllImport("dwmapi.dll")]
        static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
        [DllImport("dwmapi.dll")]
        static extern int DwmExtendFrameIntoClientArea(IntPtr hwnd, ref Margins margins);
        [StructLayout(LayoutKind.Sequential)]
        struct Margins { public int Left, Right, Top, Bottom; }
    }

    static class Program
    {
        [STAThread]
        static void Main()
        {
            var log = IoPath.Combine(IoPath.GetTempPath(), "HoloStation-start.txt");
            try
            {
                var app = new Application { ShutdownMode = ShutdownMode.OnMainWindowClose };
                app.DispatcherUnhandledException += delegate(object sender, System.Windows.Threading.DispatcherUnhandledExceptionEventArgs e)
                {
                    File.WriteAllText(log, e.Exception.ToString());
                    e.Handled = true;
                    Shutdown();
                };
                app.Run(new Shell());
            }
            catch (Exception ex)
            {
                File.WriteAllText(log, ex.ToString());
            }
        }
        static void Shutdown()
        {
            if (Application.Current != null) Application.Current.Shutdown();
        }
    }
}
