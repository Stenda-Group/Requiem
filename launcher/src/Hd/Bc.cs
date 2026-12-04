using System;
using System.Threading.Tasks;

namespace Requiem.Launcher.Hd
{
    // Block compression: decoding the game's DXT1/DXT3, and encoding the replacements as DXT1
    // (opaque) or DXT5 (with alpha). The encoder is tools/textures_hd.py's: each 4 x 4 block's
    // colours are fitted along their principal axis, then the two end colours are refined by
    // least squares on the chosen indices (cluster fit) - about 2 dB better than Pillow's, at the
    // same size and the same cost in game.
    internal static class Bc
    {
        // ------------------------------------------------------------ decoding

        public static void Decode(TexFormat format, int width, int height, byte[] data, Picture into)
        {
            int bw = Math.Max(1, (width + 3) / 4), bh = Math.Max(1, (height + 3) / 4);
            int size = format == TexFormat.DXT1 ? 8 : 16;
            var colours = new float[4, 4];
            for (int by = 0; by < bh; ++by)
                for (int bx = 0; bx < bw; ++bx)
                {
                    int o = (by * bw + bx) * size;
                    int c = format == TexFormat.DXT1 ? o : o + 8;
                    int c0 = data[c] | data[c + 1] << 8, c1 = data[c + 2] | data[c + 3] << 8;
                    Expand(c0, colours, 0);
                    Expand(c1, colours, 1);
                    bool four = format != TexFormat.DXT1 || c0 > c1;
                    for (int k = 0; k < 3; ++k)
                        if (four)
                        {
                            colours[2, k] = (2 * colours[0, k] + colours[1, k]) / 3;
                            colours[3, k] = (colours[0, k] + 2 * colours[1, k]) / 3;
                        }
                        else
                        {
                            colours[2, k] = (colours[0, k] + colours[1, k]) / 2;
                            colours[3, k] = 0;
                        }
                    uint bits = BitConverter.ToUInt32(data, c + 4);
                    for (int i = 0; i < 16; ++i)
                    {
                        int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                        if (x >= width || y >= height)
                            continue;
                        int index = (int)(bits >> (2 * i)) & 3;
                        int p = y * width + x;
                        into.Planes[0][p] = colours[index, 0];
                        into.Planes[1][p] = colours[index, 1];
                        into.Planes[2][p] = colours[index, 2];
                        if (format == TexFormat.DXT1)
                            into.Planes[3][p] = !four && index == 3 ? 0 : 255;
                        else
                        {
                            int nibble = (data[o + i / 2] >> (4 * (i & 1))) & 0xF;
                            into.Planes[3][p] = nibble * 17;
                        }
                    }
                }
        }

        private static void Expand(int c, float[,] into, int row)
        {
            int r = c >> 11 & 31, g = c >> 5 & 63, b = c & 31;
            into[row, 0] = r << 3 | r >> 2;
            into[row, 1] = g << 2 | g >> 4;
            into[row, 2] = b << 3 | b >> 2;
        }

        // ------------------------------------------------------------ encoding

        // One mip level, DXT1 (8 bytes a block) or DXT5 (16), blocks in rows; sizes under 4 are
        // padded by repeating the last row and column.
        public static byte[] Encode(Picture p, bool alpha, int workers)
        {
            int bw = Math.Max(1, (p.Width + 3) / 4), bh = Math.Max(1, (p.Height + 3) / 4);
            int size = alpha ? 16 : 8;
            var output = new byte[bw * bh * size];
            Parallel.For(0, bh, new ParallelOptions { MaxDegreeOfParallelism = workers }, by =>
            {
                var block = new float[16, 3];
                var a = new float[16];
                for (int bx = 0; bx < bw; ++bx)
                {
                    for (int i = 0; i < 16; ++i)
                    {
                        int x = Math.Min(bx * 4 + (i & 3), p.Width - 1), y = Math.Min(by * 4 + (i >> 2), p.Height - 1);
                        int s = y * p.Width + x;
                        block[i, 0] = Clamp(p.Planes[0][s]);
                        block[i, 1] = Clamp(p.Planes[1][s]);
                        block[i, 2] = Clamp(p.Planes[2][s]);
                        if (alpha)
                            a[i] = Clamp(p.Planes[3][s]);
                    }
                    int o = (by * bw + bx) * size;
                    if (alpha)
                    {
                        EncodeAlpha(a, output, o);
                        EncodeColour(block, output, o + 8);
                    }
                    else
                        EncodeColour(block, output, o);
                }
            });
            return output;
        }

        private static float Clamp(float v) => v < 0 ? 0 : v > 255 ? 255 : (float)Math.Round(v);

        private static readonly float[,] WEIGHTS = { { 1, 0 }, { 0, 1 }, { 2f / 3, 1f / 3 }, { 1f / 3, 2f / 3 } };

        private static void Quantise(double r, double g, double b, int[] q)
        {
            q[0] = (int)Math.Max(0, Math.Min(31, Math.Round(r * 31 / 255)));
            q[1] = (int)Math.Max(0, Math.Min(63, Math.Round(g * 63 / 255)));
            q[2] = (int)Math.Max(0, Math.Min(31, Math.Round(b * 31 / 255)));
        }

        private static void Palette(int[] q0, int[] q1, double[,] palette)
        {
            double[] scale = { 255.0 / 31, 255.0 / 63, 255.0 / 31 };
            for (int k = 0; k < 3; ++k)
            {
                double e0 = q0[k] * scale[k], e1 = q1[k] * scale[k];
                palette[0, k] = e0;
                palette[1, k] = e1;
                palette[2, k] = (2 * e0 + e1) / 3;
                palette[3, k] = (e0 + 2 * e1) / 3;
            }
        }

        private static double Nearest(float[,] block, double[,] palette, int[] index)
        {
            double error = 0;
            for (int i = 0; i < 16; ++i)
            {
                double best = double.MaxValue;
                int which = 0;
                for (int j = 0; j < 4; ++j)
                {
                    double dr = block[i, 0] - palette[j, 0], dg = block[i, 1] - palette[j, 1], db = block[i, 2] - palette[j, 2];
                    double d = dr * dr + dg * dg + db * db;
                    if (d < best)
                    {
                        best = d;
                        which = j;
                    }
                }
                index[i] = which;
                error += best;
            }
            return error;
        }

        private static void EncodeColour(float[,] block, byte[] output, int o)
        {
            double mr = 0, mg = 0, mb = 0;
            for (int i = 0; i < 16; ++i)
            {
                mr += block[i, 0];
                mg += block[i, 1];
                mb += block[i, 2];
            }
            mr /= 16;
            mg /= 16;
            mb /= 16;
            var cov = new double[3, 3];
            for (int i = 0; i < 16; ++i)
            {
                double r = block[i, 0] - mr, g = block[i, 1] - mg, b = block[i, 2] - mb;
                cov[0, 0] += r * r; cov[0, 1] += r * g; cov[0, 2] += r * b;
                cov[1, 1] += g * g; cov[1, 2] += g * b; cov[2, 2] += b * b;
            }
            cov[1, 0] = cov[0, 1]; cov[2, 0] = cov[0, 2]; cov[2, 1] = cov[1, 2];
            // principal axis by power iteration, from the grey diagonal
            double ax = 1 / Math.Sqrt(3), ay = ax, az = ax;
            for (int it = 0; it < 8; ++it)
            {
                double nx = cov[0, 0] * ax + cov[0, 1] * ay + cov[0, 2] * az;
                double ny = cov[1, 0] * ax + cov[1, 1] * ay + cov[1, 2] * az;
                double nz = cov[2, 0] * ax + cov[2, 1] * ay + cov[2, 2] * az;
                double n = Math.Sqrt(nx * nx + ny * ny + nz * nz) + 1e-9;
                ax = nx / n;
                ay = ny / n;
                az = nz / n;
            }
            double lo = double.MaxValue, hi = double.MinValue;
            for (int i = 0; i < 16; ++i)
            {
                double t = (block[i, 0] - mr) * ax + (block[i, 1] - mg) * ay + (block[i, 2] - mb) * az;
                lo = Math.Min(lo, t);
                hi = Math.Max(hi, t);
            }
            int[] q0 = new int[3], q1 = new int[3], n0 = new int[3], n1 = new int[3];
            Quantise(mr + ax * hi, mg + ay * hi, mb + az * hi, q0);
            Quantise(mr + ax * lo, mg + ay * lo, mb + az * lo, q1);
            var palette = new double[4, 3];
            int[] index = new int[16], trial = new int[16];
            Palette(q0, q1, palette);
            double error = Nearest(block, palette, index);
            for (int it = 0; it < 3; ++it)
            {
                // least squares: the two end colours that best fit the chosen indices
                double a00 = 1e-6, a01 = 0, a11 = 1e-6;
                var rhs = new double[2, 3];
                for (int i = 0; i < 16; ++i)
                {
                    double w0 = WEIGHTS[index[i], 0], w1 = WEIGHTS[index[i], 1];
                    a00 += w0 * w0; a01 += w0 * w1; a11 += w1 * w1;
                    for (int k = 0; k < 3; ++k)
                    {
                        rhs[0, k] += w0 * block[i, k];
                        rhs[1, k] += w1 * block[i, k];
                    }
                }
                double det = a00 * a11 - a01 * a01;
                if (Math.Abs(det) < 1e-12)
                    break;
                var e0 = new double[3];
                var e1 = new double[3];
                for (int k = 0; k < 3; ++k)
                {
                    e0[k] = Math.Max(0, Math.Min(255, (a11 * rhs[0, k] - a01 * rhs[1, k]) / det));
                    e1[k] = Math.Max(0, Math.Min(255, (a00 * rhs[1, k] - a01 * rhs[0, k]) / det));
                }
                Quantise(e0[0], e0[1], e0[2], n0);
                Quantise(e1[0], e1[1], e1[2], n1);
                Palette(n0, n1, palette);
                double newError = Nearest(block, palette, trial);
                if (newError < error)
                {
                    Array.Copy(n0, q0, 3);
                    Array.Copy(n1, q1, 3);
                    Array.Copy(trial, index, 16);
                    error = newError;
                }
            }
            int c0 = q0[0] << 11 | q0[1] << 5 | q0[2], c1 = q1[0] << 11 | q1[1] << 5 | q1[2];
            // four-colour mode needs c0 > c1: swap the ends (and their indices) where it is not so
            if (c0 < c1)
            {
                int t = c0;
                c0 = c1;
                c1 = t;
                for (int i = 0; i < 16; ++i)
                    index[i] = index[i] ^ 1;
            }
            uint bits = 0;
            if (c0 != c1)
                for (int i = 0; i < 16; ++i)
                    bits |= (uint)index[i] << (2 * i);
            output[o] = (byte)c0;
            output[o + 1] = (byte)(c0 >> 8);
            output[o + 2] = (byte)c1;
            output[o + 3] = (byte)(c1 >> 8);
            output[o + 4] = (byte)bits;
            output[o + 5] = (byte)(bits >> 8);
            output[o + 6] = (byte)(bits >> 16);
            output[o + 7] = (byte)(bits >> 24);
        }

        // Eight-value mode between the block's extremes.
        private static void EncodeAlpha(float[] a, byte[] output, int o)
        {
            float a0 = 0, a1 = 255;
            foreach (float v in a)
            {
                a0 = Math.Max(a0, v);
                a1 = Math.Min(a1, v);
            }
            var palette = new float[8];
            palette[0] = a0;
            palette[1] = a1;
            for (int k = 1; k <= 6; ++k)
                palette[k + 1] = a0 * (1 - k / 7f) + a1 * (k / 7f);
            ulong bits = 0;
            if (a0 != a1)
                for (int i = 0; i < 16; ++i)
                {
                    int best = 0;
                    float d = float.MaxValue;
                    for (int j = 0; j < 8; ++j)
                    {
                        float e = Math.Abs(a[i] - palette[j]);
                        if (e < d)
                        {
                            d = e;
                            best = j;
                        }
                    }
                    bits |= (ulong)best << (3 * i);
                }
            output[o] = (byte)a0;
            output[o + 1] = (byte)a1;
            for (int k = 0; k < 6; ++k)
                output[o + 2 + k] = (byte)(bits >> (8 * k));
        }
    }
}
