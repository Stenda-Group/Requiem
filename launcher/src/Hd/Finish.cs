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
            [Kind.Colour] = 1,
            [Kind.Normal] = 1,
            [Kind.Alpha] = 1,
            [Kind.AlphaMap] = 1,
            [Kind.Cutout] = 1,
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

    // A texture's replacement, from its picture and what Real-ESRGAN made of it.
    // tools/textures_hd.py did the same; the comments there say why each step exists.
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
        // removed), or null where it was not used or failed.
        public static byte[] Make(Kind kind, Picture rgba, Picture colour, Picture alpha, int max, int workers)
        {
            Size(rgba.Width, rgba.Height, max, out int w, out int h);
            Picture rgb = rgba.Rgb();
            Picture result;
            if (colour == null)
                result = rgb.Resize(w, h);
            else
            {
                result = RestoreGrain(KeepColours(colour, rgb), rgb).Resize(w, h);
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

        // The original's fine grain, put back where Real-ESRGAN wiped it as noise.
        public static Picture RestoreGrain(Picture enlarged, Picture original)
        {
            float before = original.HighFrequencies();
            if (before < 1.5f)
                return enlarged;
            float ratio = enlarged.Shrink(original.Width, original.Height).HighFrequencies() / before;
            if (ratio >= 0.7f)
                return enlarged;
            Picture plain = original.Resize(enlarged.Width, enlarged.Height);
            Picture blurred = plain.Blur(enlarged.Width / (float)original.Width);
            float weight = Math.Min(1f, (0.85f - ratio) / 0.85f * 1.2f);
            var result = new Picture(enlarged.Width, enlarged.Height, enlarged.Channels);
            for (int c = 0; c < result.Channels; ++c)
            {
                float[] e = enlarged.Planes[c], p = plain.Planes[c], b = blurred.Planes[c], r = result.Planes[c];
                for (int i = 0; i < r.Length; ++i)
                    r[i] = e[i] + (p[i] - b[i]) * weight;
            }
            result.ClampAll();
            return result;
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
