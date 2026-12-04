using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;

namespace Requiem.Launcher.Hd
{
    // The game's own textures, read from the .TEX file of every scene archive (Scenes\**\*.ZIP),
    // without starting the game.
    //
    // A .TEX file starts with three offsets: the table of 2048 texture records, the table of
    // their references (animations, cube faces) and the reflection texture. A record is a size,
    // its type, then the payload of ZBitmap::LoadBin: type, id, size (width << 16 | height),
    // mip level count, params, scale, checksum, a null-terminated name, then each mip level as
    // its byte count and its bytes. A paletted record ends with its palette (count, then RGBA).
    //
    // Each texture is identified as Requiem identifies it in the game (Textures.cpp): FNV-1a 64
    // over width, height and Direct3D format, then the pixels of level 0 as the game uploads
    // them. DXT1/DXT3, L8 and A8L8 are uploaded as stored; RGBA and paletted pictures become
    // A8R8G8B8, i.e. B, G, R, A in memory. Checked against the textures Requiem dumped in game:
    // every one of them is found here, byte for byte.
    internal enum TexFormat : uint
    {
        DXT1 = 0x31545844,
        DXT3 = 0x33545844,
        A8R8G8B8 = 21,
        L8 = 50,
        A8L8 = 51,
    }

    internal sealed class GameTexture
    {
        public ulong Hash;
        public TexFormat Format;
        public int Width, Height;
        public string Name;     // the game's own name ("Locations/M01/...")
        public string Archive;  // scene archive and .TEX entry it was found in (first one)
        public string Entry;
        public int Offset;      // of its record in the .TEX file

        public string FileName => Hash.ToString("x16") + ".dds";
    }

    internal static class GameTextures
    {
        private const uint PALN = 0x50414C4E, PALO = 0x50414C4F, RGBA = 0x52474241, U8V8 = 0x55385638,
                           TDXT1 = 0x44585431, TDXT3 = 0x44585433, I8 = 0x49382020;
        private const int PARAM_EMBM = 0x80, PARAM_CUBE = 0x400, PARAM_DMAP = 0x800;
        private const int TEXTURES = 2048;

        // Every distinct texture of the game, first archive first.
        public static List<GameTexture> Scan(string gameFolder, Action<int, int> progress = null)
        {
            var found = new Dictionary<ulong, GameTexture>();
            string[] archives = Archives(gameFolder);
            for (int i = 0; i < archives.Length; ++i)
            {
                using (ZipArchive zip = ZipFile.OpenRead(archives[i]))
                    foreach (ZipArchiveEntry entry in zip.Entries)
                    {
                        if (!entry.FullName.EndsWith(".TEX", StringComparison.OrdinalIgnoreCase))
                            continue;
                        byte[] tex = Read(entry);
                        foreach (int offset in Records(tex))
                        {
                            GameTexture texture = Describe(tex, offset, out _);
                            if (texture == null || found.ContainsKey(texture.Hash))
                                continue;
                            texture.Archive = archives[i];
                            texture.Entry = entry.FullName;
                            texture.Offset = offset;
                            found[texture.Hash] = texture;
                        }
                    }
                progress?.Invoke(i + 1, archives.Length);
            }
            return found.Values.ToList();
        }

        public static string[] Archives(string gameFolder)
        {
            string scenes = Path.Combine(gameFolder, "Scenes");
            if (!Directory.Exists(scenes))
                return new string[0];
            return Directory.GetFiles(scenes, "*.ZIP", SearchOption.AllDirectories)
                .OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToArray();
        }

        public static byte[] Read(ZipArchiveEntry entry)
        {
            var bytes = new byte[entry.Length];
            using (Stream stream = entry.Open())
            {
                int done = 0;
                while (done < bytes.Length)
                {
                    int n = stream.Read(bytes, done, bytes.Length - done);
                    if (n <= 0)
                        throw new InvalidDataException("archive entry too short: " + entry.FullName);
                    done += n;
                }
            }
            return bytes;
        }

        private static IEnumerable<int> Records(byte[] tex)
        {
            if (tex.Length < 12)
                yield break;
            int table = BitConverter.ToInt32(tex, 0);
            if (table < 12 || table + TEXTURES * 4 > tex.Length)
                yield break;
            for (int i = 0; i < TEXTURES; ++i)
            {
                int offset = BitConverter.ToInt32(tex, table + i * 4);
                if (offset > 0 && offset + 40 < tex.Length)
                    yield return offset;
            }
        }

        // The texture of a record, with level 0 as the game uploads it; null for what the game
        // does not upload as a plain 2D texture (cube faces, displacement and EMBM maps, PALO).
        public static GameTexture Describe(byte[] tex, int offset, out byte[] pixels)
        {
            pixels = null;
            int p = offset + 8; // LoadBin's payload
            uint type = BitConverter.ToUInt32(tex, p);
            uint packed = BitConverter.ToUInt32(tex, p + 8);
            int mips = BitConverter.ToInt32(tex, p + 12);
            int param = BitConverter.ToInt32(tex, p + 16);
            int width = (int)(packed >> 16), height = (int)(packed & 0xFFFF);
            if (mips < 1 || width < 1 || height < 1 || (param & (PARAM_CUBE | PARAM_DMAP | PARAM_EMBM)) != 0)
                return null;
            int nameEnd = Array.IndexOf(tex, (byte)0, p + 28);
            if (nameEnd < 0)
                return null;
            string name = Encoding.ASCII.GetString(tex, p + 28, nameEnd - p - 28);
            int level = nameEnd + 1;
            int size = BitConverter.ToInt32(tex, level);
            if (size <= 0 || level + 4 + size > tex.Length)
                return null;

            TexFormat format;
            byte[] data;
            switch (type)
            {
                case TDXT1:
                case TDXT3:
                    format = type == TDXT1 ? TexFormat.DXT1 : TexFormat.DXT3;
                    if (width < 4 || height < 4)
                        return null; // the game pads these: not worth enlarging
                    data = Slice(tex, level + 4, size);
                    break;
                case I8:
                    format = TexFormat.L8;
                    data = Slice(tex, level + 4, size);
                    break;
                case U8V8:
                    format = TexFormat.A8L8;
                    data = Slice(tex, level + 4, size);
                    break;
                case RGBA:
                    format = TexFormat.A8R8G8B8;
                    data = Slice(tex, level + 4, size);
                    for (int i = 0; i + 3 < data.Length; i += 4)
                    {
                        byte r = data[i];
                        data[i] = data[i + 2];
                        data[i + 2] = r;
                    }
                    break;
                case PALN:
                {
                    format = TexFormat.A8R8G8B8;
                    // the palette follows the last level
                    int after = level;
                    for (int m = 0; m < mips; ++m)
                        after += 4 + BitConverter.ToInt32(tex, after);
                    int count = BitConverter.ToInt32(tex, after);
                    if (count <= 0 || count > 256 || after + 4 + count * 4 > tex.Length)
                        return null;
                    data = new byte[size * 4];
                    for (int i = 0; i < size; ++i)
                    {
                        int index = tex[level + 4 + i];
                        if (index >= count)
                            return null;
                        int c = after + 4 + index * 4; // R, G, B, A
                        data[i * 4] = tex[c + 2];
                        data[i * 4 + 1] = tex[c + 1];
                        data[i * 4 + 2] = tex[c];
                        data[i * 4 + 3] = tex[c + 3];
                    }
                    break;
                }
                default:
                    return null; // PALO: no Direct3D texture on the PC
            }
            if (data.Length != LevelBytes(format, width, height))
                return null;
            pixels = data;
            return new GameTexture
            {
                Hash = Hash(format, width, height, data),
                Format = format,
                Width = width,
                Height = height,
                Name = name,
            };
        }

        public static int LevelBytes(TexFormat format, int width, int height)
        {
            switch (format)
            {
                case TexFormat.DXT1: return Math.Max(1, (width + 3) / 4) * Math.Max(1, (height + 3) / 4) * 8;
                case TexFormat.DXT3: return Math.Max(1, (width + 3) / 4) * Math.Max(1, (height + 3) / 4) * 16;
                case TexFormat.A8R8G8B8: return width * height * 4;
                case TexFormat.A8L8: return width * height * 2;
                default: return width * height;
            }
        }

        // FNV-1a 64, as Requiem's Examine().
        public static ulong Hash(TexFormat format, int width, int height, byte[] data)
        {
            ulong hash = 0xcbf29ce484222325ul;
            void Mix(uint value)
            {
                for (int i = 0; i < 4; ++i)
                    hash = (hash ^ ((value >> (8 * i)) & 0xFF)) * 0x100000001b3ul;
            }
            Mix((uint)width);
            Mix((uint)height);
            Mix((uint)format);
            foreach (byte b in data)
                hash = (hash ^ b) * 0x100000001b3ul;
            return hash == 0 ? 1 : hash;
        }

        private static byte[] Slice(byte[] source, int start, int length)
        {
            var copy = new byte[length];
            Buffer.BlockCopy(source, start, copy, 0, length);
            return copy;
        }
    }
}
