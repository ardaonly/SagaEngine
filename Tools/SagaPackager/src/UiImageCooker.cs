// SPDX-License-Identifier: MPL-2.0
using System.Buffers.Binary;
using System.IO.Compression;

namespace SagaPackager;

/// <summary>Cook non-interlaced 8-bit RGB/RGBA PNGs into a single RGBA8 DDS surface.</summary>
internal static class UiImageCooker
{
    private const int MaxSide = 4096;
    private const int Header = 128;

    public static byte[] Cook(string path)
    {
        if (new FileInfo(path).Length > 80 * 1024 * 1024)
            throw new InvalidDataException("UI image exceeds the input size limit.");
        var bytes = File.ReadAllBytes(path);
        ReadOnlySpan<byte> png = bytes;
        if (!png.StartsWith(new byte[] {137, 80, 78, 71, 13, 10, 26, 10}))
            throw new InvalidDataException("Expected a PNG image.");
        png = png[8..];
        int width = 0, height = 0, channels = 0;
        using var compressed = new MemoryStream();
        bool endedData = false;
        while (png.Length >= 12)
        {
            var length = BinaryPrimitives.ReadUInt32BigEndian(png);
            if (length > png.Length - 12) throw new InvalidDataException("Truncated PNG chunk.");
            var type = png.Slice(4, 4);
            var data = png.Slice(8, (int)length);
            var crc = BinaryPrimitives.ReadUInt32BigEndian(png[(8 + data.Length)..]);
            if (Crc(png.Slice(4, 4 + data.Length)) != crc)
                throw new InvalidDataException("PNG chunk checksum mismatch.");
            png = png[(12 + data.Length)..];
            if (type.SequenceEqual("IHDR"u8))
            {
                if (width != 0 || data.Length != 13 || data[8] != 8 || data[9] is not (2 or 6) ||
                    data[10] != 0 || data[11] != 0 || data[12] != 0)
                    throw new InvalidDataException("Use a non-interlaced RGB8 or RGBA8 PNG.");
                width = BinaryPrimitives.ReadInt32BigEndian(data);
                height = BinaryPrimitives.ReadInt32BigEndian(data[4..]);
                if (width is <= 0 or > MaxSide || height is <= 0 or > MaxSide)
                    throw new InvalidDataException("UI image dimensions must be 1 to 4096 pixels.");
                channels = data[9] == 6 ? 4 : 3;
            }
            else if (width == 0) throw new InvalidDataException("Missing PNG header.");
            else if (type.SequenceEqual("IDAT"u8))
            {
                if (endedData) throw new InvalidDataException("Non-contiguous PNG image data.");
                compressed.Write(data);
            }
            else if (type.SequenceEqual("IEND"u8))
            {
                if (!data.IsEmpty || !png.IsEmpty || compressed.Length < 6)
                    throw new InvalidDataException("Invalid PNG terminator.");
                compressed.Position = 0;
                return Decode(compressed, width, height, channels);
            }
            else
            {
                if (compressed.Length != 0) endedData = true;
                if (type.SequenceEqual("tRNS"u8) || type.SequenceEqual("acTL"u8) ||
                    ((type[0] & 32) == 0 && !type.SequenceEqual("PLTE"u8)))
                    throw new InvalidDataException("Unsupported PNG feature. Use a static RGBA8 image.");
            }
        }
        throw new InvalidDataException("Missing PNG terminator.");
    }

    private static byte[] Decode(Stream compressed, int width, int height, int channels)
    {
        var output = new byte[Header + width * height * 4];
        void Word(int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(output.AsSpan(offset), value);
        Word(0, 0x20534444); // DDS magic
        Word(4, 124);
        Word(8, 0x100f);
        Word(12, (uint)height);
        Word(16, (uint)width);
        Word(20, (uint)width * 4);
        Word(76, 32);
        Word(80, 0x41); // RGB and alpha
        Word(88, 32);
        Word(92, 0xff);
        Word(96, 0xff00);
        Word(100, 0xff0000);
        Word(104, 0xff000000);
        Word(108, 0x1000); // DDSCAPS_TEXTURE

        using var zlib = new ZLibStream(compressed, CompressionMode.Decompress);
        var previous = new byte[width * channels];
        var row = new byte[previous.Length];
        int offset = Header;
        for (int y = 0; y < height; ++y)
        {
            int filter = zlib.ReadByte();
            if (filter is < 0 or > 4) throw new InvalidDataException("Invalid PNG row filter.");
            zlib.ReadExactly(row);
            for (int i = 0; i < row.Length; ++i)
            {
                int left = i < channels ? 0 : row[i - channels];
                int up = previous[i];
                int diagonal = i < channels ? 0 : previous[i - channels];
                int predictor = filter switch
                {
                    0 => 0,
                    1 => left,
                    2 => up,
                    3 => (left + up) / 2,
                    _ => Paeth(left, up, diagonal)
                };
                row[i] = unchecked((byte)(row[i] + predictor));
            }
            for (int i = 0; i < row.Length; i += channels)
            {
                output[offset++] = row[i];
                output[offset++] = row[i + 1];
                output[offset++] = row[i + 2];
                output[offset++] = channels == 4 ? row[i + 3] : (byte)255;
            }
            (row, previous) = (previous, row);
        }
        if (zlib.ReadByte() != -1) throw new InvalidDataException("Excess PNG image data.");
        return output;
    }

    private static int Paeth(int a, int b, int c)
    {
        int p = a + b - c;
        int da = Math.Abs(p - a), db = Math.Abs(p - b), dc = Math.Abs(p - c);
        return da <= db && da <= dc ? a : db <= dc ? b : c;
    }

    private static uint Crc(ReadOnlySpan<byte> bytes)
    {
        uint value = uint.MaxValue;
        foreach (byte b in bytes)
        {
            value ^= b;
            for (int i = 0; i < 8; ++i)
                value = (value & 1) == 0 ? value >> 1 : (value >> 1) ^ 0xedb88320u;
        }
        return ~value;
    }
}
