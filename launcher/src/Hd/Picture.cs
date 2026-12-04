using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Threading.Tasks;

namespace Requiem.Launcher.Hd
{
    // A picture as floats, one plane per channel (R, G, B, A; or a single grey plane), 0..255.
    // Everything the generator does to a picture is here: decoding the game's formats, resizing,
    // blurring, padding, reading and writing PNG for Real-ESRGAN.
    internal sealed class Picture
    {
        public readonly int Width, Height;
        public readonly float[][] Planes;

        public Picture(int width, int height, int channels)
        {
            Width = width;
            Height = height;
            Planes = new float[channels][];
            for (int c = 0; c < channels; ++c)
                Planes[c] = new float[width * height];
        }

        private Picture(int width, int height, float[][] planes)
        {
            Width = width;
            Height = height;
            Planes = planes;
        }

        public int Channels => Planes.Length;
        public float[] this[int channel] => Planes[channel];

        public Picture Channel(int channel) => new Picture(Width, Height, new[] { (float[])Planes[channel].Clone() });

        public Picture Rgb() => new Picture(Width, Height, new[] { Planes[0], Planes[1], Planes[2] });

        public Picture WithAlpha(float[] alpha) => new Picture(Width, Height, new[] { Planes[0], Planes[1], Planes[2], alpha });

        public Picture Clone()
        {
            var planes = new float[Channels][];
            for (int c = 0; c < Channels; ++c)
                planes[c] = (float[])Planes[c].Clone();
            return new Picture(Width, Height, planes);
        }

        // ------------------------------------------------------------ the game's formats

        // Level 0 of a game texture as RGBA. Grey formats come out as grey colour; A8L8 (the
        // bump offsets) keeps its second byte as alpha, as the game's sampler reads it.
        public static Picture Decode(TexFormat format, int width, int height, byte[] data)
        {
            var p = new Picture(width, height, 4);
            float[] r = p.Planes[0], g = p.Planes[1], b = p.Planes[2], a = p.Planes[3];
            switch (format)
            {
                case TexFormat.A8R8G8B8:
                    for (int i = 0; i < width * height; ++i)
                    {
                        b[i] = data[i * 4];
                        g[i] = data[i * 4 + 1];
                        r[i] = data[i * 4 + 2];
                        a[i] = data[i * 4 + 3];
                    }
                    break;
                case TexFormat.L8:
                    for (int i = 0; i < width * height; ++i)
                    {
                        r[i] = g[i] = b[i] = data[i];
                        a[i] = 255;
                    }
                    break;
                case TexFormat.A8L8:
                    for (int i = 0; i < width * height; ++i)
                    {
                        r[i] = g[i] = b[i] = data[i * 2];
                        a[i] = data[i * 2 + 1];
                    }
                    break;
                default:
                    Bc.Decode(format, width, height, data, p);
                    break;
            }
            return p;
        }

        // ------------------------------------------------------------ measures

        public float Min(int channel)
        {
            float min = float.MaxValue;
            foreach (float v in Planes[channel])
                if (v < min)
                    min = v;
            return min;
        }

        public float Mean(int channel)
        {
            double sum = 0;
            foreach (float v in Planes[channel])
                sum += v;
            return (float)(sum / Planes[channel].Length);
        }

        // Share of the pixels of "channel" that are at most "low" or at least "high".
        public float ShareAtEnds(int channel, float low, float high)
        {
            int n = 0;
            foreach (float v in Planes[channel])
                if (v <= low || v >= high)
                    ++n;
            return n / (float)Planes[channel].Length;
        }

        // Mean absolute difference between the picture and its blur at sigma 1: how much fine
        // detail there is (tools/textures_hd.py: high_frequencies).
        public float HighFrequencies()
        {
            Picture blurred = Blur(1f);
            double sum = 0;
            for (int c = 0; c < Channels; ++c)
            {
                float[] a = Planes[c], b = blurred.Planes[c];
                for (int i = 0; i < a.Length; ++i)
                    sum += Math.Abs(a[i] - b[i]);
            }
            return (float)(sum / (Channels * (double)Width * Height));
        }

        // ------------------------------------------------------------ resampling

        // Lanczos 3, separable; when shrinking, the kernel is widened by the ratio (as Pillow's
        // resize), so that a reduction averages instead of skipping pixels.
        public Picture Resize(int width, int height)
        {
            if (width == Width && height == Height)
                return Clone();
            Picture across = ResizeAxis(this, width, true);
            return ResizeAxis(across, height, false);
        }

        // Plain average of each "factor" x "factor" square (Pillow's BOX reduction).
        public Picture Shrink(int width, int height)
        {
            var result = new Picture(width, height, Channels);
            double fx = Width / (double)width, fy = Height / (double)height;
            for (int c = 0; c < Channels; ++c)
            {
                float[] src = Planes[c], dst = result.Planes[c];
                for (int y = 0; y < height; ++y)
                {
                    int y0 = (int)(y * fy), y1 = Math.Max(y0 + 1, (int)((y + 1) * fy));
                    for (int x = 0; x < width; ++x)
                    {
                        int x0 = (int)(x * fx), x1 = Math.Max(x0 + 1, (int)((x + 1) * fx));
                        double sum = 0;
                        for (int yy = y0; yy < y1; ++yy)
                            for (int xx = x0; xx < x1; ++xx)
                                sum += src[yy * Width + xx];
                        dst[y * width + x] = (float)(sum / ((y1 - y0) * (x1 - x0)));
                    }
                }
            }
            return result;
        }

        private static double Lanczos(double x)
        {
            if (x == 0)
                return 1;
            if (x <= -3 || x >= 3)
                return 0;
            double px = Math.PI * x;
            return 3 * Math.Sin(px) * Math.Sin(px / 3) / (px * px);
        }

        private struct Taps
        {
            public int[] Start;
            public float[][] Weights;
        }

        private static Taps Kernel(int source, int target)
        {
            double scale = source / (double)target;
            double support = 3 * Math.Max(1, scale);
            double stretch = Math.Max(1, scale);
            var taps = new Taps { Start = new int[target], Weights = new float[target][] };
            for (int i = 0; i < target; ++i)
            {
                double centre = (i + 0.5) * scale;
                int first = (int)Math.Floor(centre - support + 0.5);
                int last = (int)Math.Ceiling(centre + support - 0.5);
                first = Math.Max(first, 0);
                last = Math.Min(last, source);
                var w = new float[Math.Max(1, last - first)];
                double total = 0;
                for (int j = first; j < last; ++j)
                {
                    double v = Lanczos((j + 0.5 - centre) / stretch);
                    w[j - first] = (float)v;
                    total += v;
                }
                if (total != 0)
                    for (int k = 0; k < w.Length; ++k)
                        w[k] = (float)(w[k] / total);
                taps.Start[i] = first;
                taps.Weights[i] = w;
            }
            return taps;
        }

        private static Picture ResizeAxis(Picture p, int size, bool horizontal)
        {
            int width = horizontal ? size : p.Width, height = horizontal ? p.Height : size;
            var result = new Picture(width, height, p.Channels);
            Taps taps = Kernel(horizontal ? p.Width : p.Height, size);
            for (int c = 0; c < p.Channels; ++c)
            {
                float[] src = p.Planes[c], dst = result.Planes[c];
                if (horizontal)
                {
                    for (int y = 0; y < height; ++y)
                    {
                        int row = y * p.Width;
                        for (int x = 0; x < width; ++x)
                        {
                            float[] w = taps.Weights[x];
                            int s = row + taps.Start[x];
                            float sum = 0;
                            for (int k = 0; k < w.Length; ++k)
                                sum += src[s + k] * w[k];
                            dst[y * width + x] = sum;
                        }
                    }
                }
                else
                {
                    for (int y = 0; y < height; ++y)
                    {
                        float[] w = taps.Weights[y];
                        int s0 = taps.Start[y];
                        for (int x = 0; x < width; ++x)
                        {
                            float sum = 0;
                            for (int k = 0; k < w.Length; ++k)
                                sum += src[(s0 + k) * width + x] * w[k];
                            dst[y * width + x] = sum;
                        }
                    }
                }
            }
            return result;
        }

        // Gaussian blur of standard deviation "sigma", as Pillow's GaussianBlur(radius=sigma): three
        // passes of an "extended" box blur (a box of fractional radius), each way, edges extended.
        // Its cost does not grow with sigma.
        public Picture Blur(float sigma)
        {
            const int passes = 3;
            double sigma2 = sigma * (double)sigma / passes;
            double length = Math.Sqrt(12.0 * sigma2 + 1.0);
            int whole = (int)Math.Floor((length - 1.0) / 2.0);
            double part = (2 * whole + 1) * (whole * (whole + 1) - 3 * sigma2);
            part /= 6 * (sigma2 - (whole + 1) * (whole + 1));
            var result = Clone();
            var line = new float[Math.Max(Width, Height)];
            var output = new float[line.Length];
            foreach (float[] plane in result.Planes)
                for (int pass = 0; pass < passes; ++pass)
                {
                    for (int y = 0; y < Height; ++y)
                    {
                        Array.Copy(plane, y * Width, line, 0, Width);
                        BoxLine(line, output, Width, whole, (float)part);
                        Array.Copy(output, 0, plane, y * Width, Width);
                    }
                    for (int x = 0; x < Width; ++x)
                    {
                        for (int y = 0; y < Height; ++y)
                            line[y] = plane[y * Width + x];
                        BoxLine(line, output, Height, whole, (float)part);
                        for (int y = 0; y < Height; ++y)
                            plane[y * Width + x] = output[y];
                    }
                }
            return result;
        }

        // One line through a box of radius "whole" plus "part" of the two next pixels.
        private static void BoxLine(float[] src, float[] dst, int n, int whole, float part)
        {
            float scale = 1f / (2 * whole + 1 + 2 * part);
            double sum = 0;
            for (int k = -whole; k <= whole; ++k)
                sum += src[Clamp(k, n)];
            for (int i = 0; i < n; ++i)
            {
                dst[i] = (float)((sum + part * (src[Clamp(i - whole - 1, n)] + src[Clamp(i + whole + 1, n)])) * scale);
                sum += src[Clamp(i + whole + 1, n)] - src[Clamp(i - whole, n)];
            }
        }

        private static int Clamp(int v, int size) => v < 0 ? 0 : v >= size ? size - 1 : v;

        // The picture surrounded by its own opposite edges, as the GPU sees a repeating texture.
        public Picture WrapPad(int margin)
        {
            margin = Math.Min(margin, Math.Min(Width, Height));
            int w = Width + 2 * margin, h = Height + 2 * margin;
            var result = new Picture(w, h, Channels);
            for (int c = 0; c < Channels; ++c)
            {
                float[] src = Planes[c], dst = result.Planes[c];
                for (int y = 0; y < h; ++y)
                {
                    int sy = ((y - margin) % Height + Height) % Height;
                    for (int x = 0; x < w; ++x)
                    {
                        int sx = ((x - margin) % Width + Width) % Width;
                        dst[y * w + x] = src[sy * Width + sx];
                    }
                }
            }
            return result;
        }

        public Picture Crop(int left, int top, int width, int height)
        {
            var result = new Picture(width, height, Channels);
            for (int c = 0; c < Channels; ++c)
                for (int y = 0; y < height; ++y)
                    Array.Copy(Planes[c], (top + y) * Width + left, result.Planes[c], y * width, width);
            return result;
        }

        public void ClampAll()
        {
            foreach (float[] plane in Planes)
                for (int i = 0; i < plane.Length; ++i)
                    plane[i] = plane[i] < 0 ? 0 : plane[i] > 255 ? 255 : plane[i];
        }

        // ------------------------------------------------------------ PNG, for Real-ESRGAN

        // One or three channels as an 8-bit RGB PNG (grey is written on all three).
        public void SavePng(string path)
        {
            using (var bitmap = new Bitmap(Width, Height, PixelFormat.Format24bppRgb))
            {
                BitmapData data = bitmap.LockBits(new Rectangle(0, 0, Width, Height), ImageLockMode.WriteOnly,
                                                  PixelFormat.Format24bppRgb);
                var row = new byte[data.Stride];
                float[] r = Planes[0], g = Channels >= 3 ? Planes[1] : r, b = Channels >= 3 ? Planes[2] : r;
                for (int y = 0; y < Height; ++y)
                {
                    for (int x = 0; x < Width; ++x)
                    {
                        int i = y * Width + x;
                        row[x * 3] = Byte(b[i]);
                        row[x * 3 + 1] = Byte(g[i]);
                        row[x * 3 + 2] = Byte(r[i]);
                    }
                    Marshal.Copy(row, 0, data.Scan0 + y * data.Stride, data.Stride);
                }
                bitmap.UnlockBits(data);
                bitmap.Save(path, ImageFormat.Png);
            }
        }

        public static Picture LoadPng(string path, bool grey)
        {
            using (var file = new Bitmap(path))
            using (var bitmap = file.Clone(new Rectangle(0, 0, file.Width, file.Height), PixelFormat.Format24bppRgb))
            {
                var p = new Picture(bitmap.Width, bitmap.Height, grey ? 1 : 3);
                BitmapData data = bitmap.LockBits(new Rectangle(0, 0, bitmap.Width, bitmap.Height), ImageLockMode.ReadOnly,
                                                  PixelFormat.Format24bppRgb);
                var row = new byte[data.Stride];
                for (int y = 0; y < p.Height; ++y)
                {
                    Marshal.Copy(data.Scan0 + y * data.Stride, row, 0, data.Stride);
                    for (int x = 0; x < p.Width; ++x)
                    {
                        int i = y * p.Width + x;
                        if (grey)
                            p.Planes[0][i] = (row[x * 3] + row[x * 3 + 1] + row[x * 3 + 2]) / 3f;
                        else
                        {
                            p.Planes[2][i] = row[x * 3];
                            p.Planes[1][i] = row[x * 3 + 1];
                            p.Planes[0][i] = row[x * 3 + 2];
                        }
                    }
                }
                bitmap.UnlockBits(data);
                return p;
            }
        }

        public static byte Byte(float v) => v <= 0 ? (byte)0 : v >= 255 ? (byte)255 : (byte)(v + 0.5f);
    }
}
