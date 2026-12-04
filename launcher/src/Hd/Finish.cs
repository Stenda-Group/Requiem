using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Requiem.Launcher.Hd
{
    // What a texture is, and so how it is enlarged.
    internal enum Kind
    {
        Colour,   // an opaque picture: Real-ESRGAN
        Normal,   // a normal map (bluish, centred on 128, 128, 255): Real-ESRGAN, then renormalised
        Alpha,    // a soft alpha that draws a shape (leaves, smoke, decals): Real-ESRGAN on both
        AlphaMap, // the alpha holds a map (gloss, height), not a shape: plain enlargement of the alpha,
                  // Real-ESRGAN smeared its grain into blotches and seams
        Cutout,   // alpha-tested (foliage, fences, hair): Real-ESRGAN on the colour and the alpha
        Flat,     // almost no detail: a plain enlargement, Real-ESRGAN would only add noise
        Bump,     // bump offsets (A8L8): data, not a picture - a plain enlargement
    }

    // The recipe of a replacement, and the version of each part of it. A replacement is made
    // again only when the recipe of its texture has changed (Generator.cs): to redo the normal
    // maps, raise KINDS[Kind.Normal]; to redo one texture, add it to REDO. Everything else is kept.
    internal static class Recipe
    {
        // Real-ESRGAN, its model and the padding around the picture: changing them changes every
        // replacement that goes through it.
        public const string UPSCALE = "x4plus.1";

        public static readonly Dictionary<Kind, int> KINDS = new Dictionary<Kind, int>
        {
            [Kind.Colour] = 2, // 2: grain put back region by region, fine grain on skin and cloth
            [Kind.Normal] = 2,
            [Kind.Alpha] = 2,
            [Kind.AlphaMap] = 2,
            [Kind.Cutout] = 2,
            [Kind.Flat] = 1,
            [Kind.Bump] = 1,
        };

        // One texture to make again, after a fix that concerns it alone: "hash" -> a number to raise.
        public static readonly Dictionary<ulong, int> REDO = new Dictionary<ulong, int>();

        public static bool UsesEsrgan(Kind kind) => kind != Kind.Flat && kind != Kind.Bump;

        // Real-ESRGAN on the alpha as well, as a grey picture of its own.
        public static bool AlphaThroughEsrgan(Kind kind) => kind == Kind.Cutout || kind == Kind.Alpha;

        public static string Of(ulong hash, Kind kind, int max)
        {
            var text = new StringBuilder();
            text.Append(kind.ToString().ToLowerInvariant()).Append('.').Append(KINDS[kind]);
            if (UsesEsrgan(kind))
                text.Append('/').Append(UPSCALE);
            text.Append("/max").Append(max);
            if (REDO.TryGetValue(hash, out int redo))
                text.Append("/r").Append(redo);
            return text.ToString();
        }
    }

    // A texture's replacement, from its picture and what Real-ESRGAN made of it. Why each step:
    //  - most of the game's textures repeat (walls, floors, cloth): the picture is padded with its
    //    own opposite edges before the upscale and cropped after, so it still tiles without a seam;
    //  - the colours stay the original's: Real-ESRGAN's detail is kept, its low frequencies (where
    //    it greys the game's tints) are replaced by those of the plain enlargement;
    //  - fine grain (grass, gravel, plaster, skin, cloth) that Real-ESRGAN wiped as noise is put
    //    back from the plain enlargement, measured region by region;
    //  - normal maps are renormalised: Real-ESRGAN treats them as colours and shortens the vectors;
    //  - every mip level is computed from the full picture, and for cut-outs the alpha of each
    //    level is rescaled to keep the coverage of the first: without it foliage and fences thin
    //    out and vanish in the distance (the alpha test keeps fewer pixels as averages fall);
    //  - every Real-ESRGAN output is checked against its input: the program sometimes writes a
    //    black picture without an error.
    internal static class Finish
    {
        public const int ALPHA_TEST = 128; // the game's alpha-test reference (D3DRS_ALPHAREF)
        public const int SCALE = 4;        // Real-ESRGAN x4plus

        public static bool HasAlpha(Picture rgba) => rgba.Min(3) < 250;

        public static bool IsCutout(Picture rgba) => rgba.ShareAtEnds(3, 15.5f, 239.5f) > 0.85f;

        public static bool IsNormalMap(Picture rgba)
        {
            float r = rgba.Mean(0), g = rgba.Mean(1), b = rgba.Mean(2);
            return b > 200 && Math.Abs(r - 128) < 24 && Math.Abs(g - 128) < 24;
        }

        public static Kind Classify(TexFormat format, Picture rgba)
        {
            if (format == TexFormat.A8L8)
                return Kind.Bump;
            bool alpha = HasAlpha(rgba);
            if (alpha && IsCutout(rgba))
                return Kind.Cutout;
            if (rgba.Rgb().HighFrequencies() < FLAT)
                return Kind.Flat;
            // a shape has many fully clear or fully opaque pixels; a map has almost none
            if (alpha)
                return rgba.ShareAtEnds(3, 15.5f, 239.5f) >= 0.25f ? Kind.Alpha : Kind.AlphaMap;
            return IsNormalMap(rgba) ? Kind.Normal : Kind.Colour;
        }

        public const float FLAT = 0.5f;

        // The size of the replacement: four times the original, halved until it fits "max".
        public static void Size(int width, int height, int max, out int w, out int h)
        {
            w = width * SCALE;
            h = height * SCALE;
            while (Math.Max(w, h) > max && Math.Min(w, h) > 1)
            {
                w /= 2;
                h /= 2;
            }
        }

        // Margin of the padding around a picture given to Real-ESRGAN, so that a repeating
        // texture is enlarged without a seam: what the model looks at around a pixel.
        public static int Margin(Picture p) => Math.Min(12, Math.Min(p.Width, p.Height));

        // The DDS file of a texture. "colour" and "alpha" are Real-ESRGAN's pictures (padding
        // removed), or null where it was not used or failed. "seed": the texture's hash, so that
        // its fine grain comes out the same on every PC.
        public static byte[] Make(Kind kind, Picture rgba, Picture colour, Picture alpha, int max, int workers, ulong seed)
        {
            Size(rgba.Width, rgba.Height, max, out int w, out int h);
            Picture rgb = rgba.Rgb();
            Picture result;
            if (colour == null)
                result = rgb.Resize(w, h);
            else
            {
                result = RestoreGrain(KeepColours(colour, rgb), rgb);
                if (kind == Kind.Colour)
                    result = FineGrain(result, rgb, seed);
                result = result.Resize(w, h);
                if (kind == Kind.Normal)
                    Renormalise(result);
            }
            // bump offsets keep their second channel whatever it holds
            bool hasAlpha = kind == Kind.Alpha || kind == Kind.AlphaMap || kind == Kind.Cutout || kind == Kind.Bump ||
                            (kind == Kind.Flat && HasAlpha(rgba));
            if (hasAlpha)
            {
                Picture original = rgba.Channel(3);
                Picture mask;
                if (alpha == null)
                    mask = original.Resize(w, h);
                else if (kind == Kind.Cutout)
                    mask = alpha.Resize(w, h);
                else
                    mask = RestoreGrain(alpha, original).Resize(w, h);
                mask.ClampAll();
                result = result.WithAlpha(mask.Planes[0]);
            }
            result.ClampAll();
            return Dds(result, hasAlpha, kind == Kind.Cutout, workers);
        }

        // Real-ESRGAN's detail with the original's colours (its low frequencies).
        public static Picture KeepColours(Picture enlarged, Picture original)
        {
            float radius = Math.Max(2f, enlarged.Width / (float)original.Width * 1.5f);
            Picture plain = original.Resize(enlarged.Width, enlarged.Height);
            Picture baseBlur = plain.Blur(radius), detailBlur = enlarged.Blur(radius);
            var result = new Picture(enlarged.Width, enlarged.Height, enlarged.Channels);
            for (int c = 0; c < result.Channels; ++c)
            {
                float[] e = enlarged.Planes[c], eb = detailBlur.Planes[c], b = baseBlur.Planes[c], r = result.Planes[c];
                for (int i = 0; i < r.Length; ++i)
                    r[i] = b[i] + e[i] - eb[i];
            }
            result.ClampAll();
            return result;
        }

        // How much fine grain a picture has, region by region: the mean over its channels of
        // the gap to its blur at sigma 1 (as HighFrequencies), smoothed over a few pixels.
        private static Picture GrainMap(Picture p)
        {
            Picture blurred = p.Blur(1f);
            var map = new Picture(p.Width, p.Height, 1);
            float[] m = map.Planes[0];
            for (int c = 0; c < p.Channels; ++c)
            {
                float[] a = p.Planes[c], b = blurred.Planes[c];
                for (int i = 0; i < m.Length; ++i)
                    m[i] += Math.Abs(a[i] - b[i]) / p.Channels;
            }
            return map.Blur(3f);
        }

        // Below this much grain, a region of the original is smooth: nothing was lost there.
        private static float Grainy(float original) => Math.Max(0f, Math.Min(1f, original - 1f));

        // The original's fine grain, put back where Real-ESRGAN wiped it as noise. Judged region
        // by region: on a face or a pair of jeans, the eyes, the hair and the seams stay sharp and
        // keep the picture's average up (77 to 81 % of the grain kept), while the skin and the
        // cloth in between come out smooth - a threshold on the whole picture never saw them.
        public static Picture RestoreGrain(Picture enlarged, Picture original)
        {
            float[] before = GrainMap(original).Planes[0];
            float[] after = GrainMap(enlarged.Shrink(original.Width, original.Height)).Planes[0];
            var weight = new Picture(original.Width, original.Height, 1);
            float[] wt = weight.Planes[0];
            bool any = false;
            for (int i = 0; i < wt.Length; ++i)
            {
                float ratio = after[i] / (before[i] + 0.5f);
                wt[i] = Math.Max(0f, Math.Min(1f, (0.85f - ratio) / 0.85f * 1.2f)) * Grainy(before[i]);
                any |= wt[i] > 0;
            }
            if (!any)
                return enlarged;
            float[] w = weight.Resize(enlarged.Width, enlarged.Height).Planes[0];
            Picture plain = original.Resize(enlarged.Width, enlarged.Height);
            Picture blurred = plain.Blur(enlarged.Width / (float)original.Width);
            var result = new Picture(enlarged.Width, enlarged.Height, enlarged.Channels);
            for (int c = 0; c < result.Channels; ++c)
            {
                float[] e = enlarged.Planes[c], p = plain.Planes[c], b = blurred.Planes[c], r = result.Planes[c];
                for (int i = 0; i < r.Length; ++i)
                    r[i] = e[i] + (p[i] - b[i]) * Math.Max(0f, Math.Min(1f, w[i]));
            }
            result.ClampAll();
            return result;
        }

        public const float FINE_GRAIN = 1.0f; // the lost grain given back as fine grain: DXT1 eats part of it

        // What remains lost after RestoreGrain is grain finer than the original's pixels: the
        // original cannot give it back, so it is drawn - a fixed noise, as fine as the new pixels,
        // as strong as what is missing there, in light only (the colours keep their hue). It is
        // what keeps a face from looking waxy up close. Opaque pictures only: noise in a normal
        // map or an alpha would be relief or holes, not grain.
        public static Picture FineGrain(Picture enlarged, Picture original, ulong seed)
        {
            float[] before = GrainMap(original).Planes[0];
            float[] after = GrainMap(enlarged.Shrink(original.Width, original.Height)).Planes[0];
            var lost = new Picture(original.Width, original.Height, 1);
            float[] l = lost.Planes[0];
            bool any = false;
            for (int i = 0; i < l.Length; ++i)
            {
                l[i] = Math.Max(0f, before[i] - after[i]) * Grainy(before[i]);
                any |= l[i] > 0;
            }
            if (!any)
                return enlarged;
            float[] amount = lost.Resize(enlarged.Width, enlarged.Height).Planes[0];
            float[] noise = Noise(enlarged.Width, enlarged.Height, seed);
            var result = new Picture(enlarged.Width, enlarged.Height, enlarged.Channels);
            int n = enlarged.Channels;
            for (int i = 0; i < noise.Length; ++i)
            {
                float light = 1f;
                for (int c = 0; c < n; ++c)
                    light += enlarged.Planes[c][i] / n;
                // mean of |x| to standard deviation: x 1.25
                float grain = noise[i] * Math.Max(0f, amount[i]) * FINE_GRAIN * 1.25f / light;
                for (int c = 0; c < n; ++c)
                    result.Planes[c][i] = enlarged.Planes[c][i] * (1f + grain);
            }
            result.ClampAll();
            return result;
        }

        // A Gaussian noise of standard deviation 1, slightly softened (sigma 0.6), drawn from the
        // seed alone (SplitMix64 and Box-Muller): the same picture on every PC and every run.
        private static float[] Noise(int width, int height, ulong seed)
        {
            var noise = new Picture(width, height, 1);
            float[] v = noise.Planes[0];
            ulong state = seed;
            double Next()
            {
                ulong z = state += 0x9E3779B97F4A7C15UL;
                z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL;
                z = (z ^ (z >> 27)) * 0x94D049BB133111EBUL;
                z ^= z >> 31;
                return ((z >> 11) + 0.5) / 9007199254740992.0; // in (0, 1)
            }
            for (int i = 0; i < v.Length; ++i)
                v[i] = (float)(Math.Sqrt(-2 * Math.Log(Next())) * Math.Cos(2 * Math.PI * Next()));
            v = noise.Blur(0.6f).Planes[0];
            double sum = 0;
            foreach (float x in v)
                sum += x * (double)x;
            float scale = (float)(1 / Math.Sqrt(sum / v.Length + 1e-12));
            for (int i = 0; i < v.Length; ++i)
                v[i] *= scale;
            return v;
        }

        // Real-ESRGAN treats a normal map as colours and shortens its vectors.
        public static void Renormalise(Picture p)
        {
            for (int i = 0; i < p.Planes[0].Length; ++i)
            {
                double x = p.Planes[0][i] / 127.5 - 1, y = p.Planes[1][i] / 127.5 - 1, z = p.Planes[2][i] / 127.5 - 1;
                double length = Math.Max(Math.Sqrt(x * x + y * y + z * z), 1e-4);
                p.Planes[0][i] = (float)Math.Min(255, Math.Max(0, (x / length + 1) * 127.5));
                p.Planes[1][i] = (float)Math.Min(255, Math.Max(0, (y / length + 1) * 127.5));
                p.Planes[2][i] = (float)Math.Min(255, Math.Max(0, (z / length + 1) * 127.5));
            }
        }

        // ------------------------------------------------------------ mip levels and DDS

        // Share of the pixels that pass the alpha test once alpha is multiplied by "scale".
        private static float Coverage(float[] alpha, float scale)
        {
            int passed = 0;
            foreach (float v in alpha)
                if (Math.Round(v) * scale >= ALPHA_TEST)
                    ++passed;
            return passed / (float)alpha.Length;
        }

        // Rescales the alpha of a mip level so that as many pixels pass the test as in level 0:
        // without it, foliage and fences thin out and vanish in the distance.
        private static void KeepCoverage(float[] alpha, float target)
        {
            if (target <= 0 || Coverage(alpha, 1) >= target)
                return;
            float low = 1, high = 8;
            for (int i = 0; i < 12; ++i)
            {
                float middle = (low + high) / 2;
                if (Coverage(alpha, middle) < target)
                    low = middle;
                else
                    high = middle;
            }
            for (int i = 0; i < alpha.Length; ++i)
                alpha[i] = Math.Min(255, (float)Math.Round(alpha[i]) * high);
        }

        // Each level from the full picture (halving the previous one piles up the blur): first a
        // plain average down to three times the target, then Lanczos, as Pillow's reducing_gap.
        private static Picture Level(Picture full, int w, int h)
        {
            int fx = Math.Max(1, full.Width / w / 3), fy = Math.Max(1, full.Height / h / 3);
            Picture source = fx > 1 || fy > 1 ? full.Shrink(full.Width / fx, full.Height / fy) : full;
            return source.Resize(w, h);
        }

        public static byte[] Dds(Picture image, bool alpha, bool cutout, int workers)
        {
            var levels = new List<byte[]>();
            float target = cutout ? Coverage(image.Planes[3], 1) : 0;
            Picture level = image;
            while (true)
            {
                levels.Add(Bc.Encode(level, alpha, workers));
                if (level.Width == 1 && level.Height == 1)
                    break;
                level = Level(image, Math.Max(1, level.Width / 2), Math.Max(1, level.Height / 2));
                if (cutout)
                    KeepCoverage(level.Planes[3], target);
            }
            using (var output = new MemoryStream())
            {
                var writer = new BinaryWriter(output);
                const int DDSD = 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000 | 0x20000; // caps, size, format, linear size, mips
                int block = alpha ? 16 : 8;
                writer.Write(Encoding.ASCII.GetBytes("DDS "));
                writer.Write(124);
                writer.Write(DDSD);
                writer.Write(image.Height);
                writer.Write(image.Width);
                writer.Write(Math.Max(1, (image.Width + 3) / 4) * Math.Max(1, (image.Height + 3) / 4) * block);
                writer.Write(0);
                writer.Write(levels.Count);
                writer.Write(new byte[44]);
                writer.Write(32);
                writer.Write(0x4); // DDPF_FOURCC
                writer.Write(Encoding.ASCII.GetBytes(alpha ? "DXT5" : "DXT1"));
                writer.Write(new byte[20]);
                writer.Write(0x1000 | 0x8 | 0x400000); // texture, complex, mipmap
                writer.Write(new byte[16]);
                foreach (byte[] data in levels)
                    writer.Write(data);
                writer.Flush();
                return output.ToArray();
            }
        }
    }
}
