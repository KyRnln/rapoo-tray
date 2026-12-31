using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace BatteryMonitor.Models
{
    // 0x25 的参数区。首字节是预设 ID，底座的物理位置由 0x2E 另行指定。
    internal sealed class Zg4Eq
    {
        public const int BandCount = 10;
        public const int FirstCustomId = 0x9C;
        private const int HeaderSize = 3;
        private const int BandSize = 6;
        private const int PacketSize = HeaderSize + BandSize * BandCount;

        public sealed class Band
        {
            [JsonPropertyName("freq")]
            public int Frequency { get; set; }
            public double Q { get; set; }
            public double Gain { get; set; }
            public int Type { get; set; }
            public bool SupportsGain => Type >= 2;

            public void ChangeType(int type)
            {
                if (type == Type) return;
                Type = type;
                Q = type == 2 ? 1.4 : 0.7;
                if (!SupportsGain) Gain = 0;
            }
        }

        public byte SlotId { get; set; }
        public double MasterGain { get; set; }
        public Band[] Bands { get; } = new Band[BandCount];

        private Zg4Eq() { }

        private bool IsValid => MasterGain is >= -18 and <= 18 && Bands.All(b =>
            b != null && b.Frequency is >= 20 and <= 20000 && b.Q is >= 0.1 and <= 10 &&
            b.Gain is >= -18 and <= 18 && b.Type is >= 0 and <= 4);

        private sealed record OfficialPreset(byte Id, string Name, double MasterGain, Band[] Bands);

        internal static List<Zg4EqPreset> ReadOfficialPresets()
        {
            using var stream = typeof(Zg4Eq).Assembly.GetManifestResourceStream("BatteryMonitor.res.zg4_eq_presets.json")
                ?? throw new InvalidDataException("缺少内置均衡器预设。");
            var options = new JsonSerializerOptions { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };
            var entries = JsonSerializer.Deserialize<OfficialPreset[]>(stream, options);
            if (entries is not { Length: 23 }) throw new InvalidDataException("内置均衡器预设数量有误。");

            var presets = new List<Zg4EqPreset>(entries.Length);
            foreach (var entry in entries)
            {
                if (entry == null || entry.Id != presets.Count || string.IsNullOrWhiteSpace(entry.Name) ||
                    entry.Bands is not { Length: BandCount })
                    throw new InvalidDataException("内置均衡器预设格式有误。");
                var eq = new Zg4Eq { SlotId = entry.Id, MasterGain = entry.MasterGain };
                entry.Bands.CopyTo(eq.Bands, 0);
                presets.Add(new(entry.Name, eq.Encode()));
            }
            return presets;
        }

        public static Zg4Eq? Decode(byte[]? data)
        {
            if (data?.Length != PacketSize) return null;
            var eq = new Zg4Eq
            {
                SlotId = data[0],
                MasterGain = BinaryPrimitives.ReadInt16LittleEndian(data.AsSpan(1)) / 100.0
            };
            for (int i = 0; i < BandCount; i++)
            {
                var bytes = data.AsSpan(HeaderSize + BandSize * i, BandSize);
                eq.Bands[i] = new Band
                {
                    Frequency = BinaryPrimitives.ReadUInt16LittleEndian(bytes),
                    Q = bytes[2] / 10.0,
                    Gain = BinaryPrimitives.ReadInt16LittleEndian(bytes[3..]) / 10.0,
                    Type = bytes[5]
                };
            }
            return eq.IsValid ? eq : null;
        }

        public byte[] Encode()
        {
            if (!IsValid) throw new InvalidOperationException("均衡器参数超出设备支持的范围。");
            var data = new byte[PacketSize];
            data[0] = SlotId;
            BinaryPrimitives.WriteInt16LittleEndian(data.AsSpan(1), Quantize(MasterGain, 100));
            for (int i = 0; i < BandCount; i++)
            {
                var band = Bands[i];
                var bytes = data.AsSpan(HeaderSize + BandSize * i, BandSize);
                BinaryPrimitives.WriteUInt16LittleEndian(bytes, (ushort)band.Frequency);
                bytes[2] = (byte)Quantize(band.Q, 10);
                BinaryPrimitives.WriteInt16LittleEndian(bytes[3..], Quantize(band.Gain, 10));
                bytes[5] = (byte)band.Type;
            }
            return data;
        }

        private static short Quantize(double value, int scale) =>
            (short)Math.Round(value * scale, MidpointRounding.AwayFromZero);

        public static byte? NextSlot(IEnumerable<byte> used)
        {
            var occupied = used.ToHashSet();
            for (int id = byte.MaxValue; id >= FirstCustomId; id--)
            {
                if (!occupied.Contains((byte)id)) return (byte)id;
            }
            return null;
        }
    }

    internal sealed record Zg4EqPreset(string Name, byte[] Parameters)
    {
        internal byte Id => Parameters[0];
        internal bool IsLocal => Id >= Zg4Eq.FirstCustomId;
    }

    // 每次修改前重新读取，多个设备窗口可以共用同一份本地预设。
    internal sealed class Zg4EqLibrary(string path)
    {
        public List<Zg4EqPreset> Read()
        {
            if (!File.Exists(path)) return new();
            var presets = JsonSerializer.Deserialize<List<Zg4EqPreset>>(File.ReadAllBytes(path));
            var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var ids = new HashSet<byte>();
            if (presets == null || presets.Any(p => p == null || string.IsNullOrWhiteSpace(p.Name) ||
                !names.Add(p.Name) || Zg4Eq.Decode(p.Parameters) == null ||
                !p.IsLocal || !ids.Add(p.Id)))
                throw new InvalidDataException("本地均衡器预设格式有误。");
            return presets;
        }

        public List<Zg4EqPreset> Save(string name, Zg4Eq eq, Zg4EqPreset? selected, IEnumerable<byte> reserved)
        {
            var presets = Read();
            var parameters = eq.Encode();
            int index = presets.FindIndex(p => string.Equals(p.Name, name, StringComparison.OrdinalIgnoreCase));
            if (selected is { IsLocal: true } && string.Equals(selected.Name, name, StringComparison.OrdinalIgnoreCase))
            {
                index = FindOriginal(presets, selected);
                parameters[0] = selected.Id;
                presets[index] = new(name, parameters);
            }
            else
            {
                if (index >= 0) throw new InvalidOperationException("预设名称已存在，请换个名称。");
                var used = presets.Select(p => p.Id).Concat(reserved);
                parameters[0] = Zg4Eq.NextSlot(used) ?? throw new InvalidOperationException("自定义预设已满。");
                presets.Add(new(name, parameters));
            }
            Write(presets);
            return presets;
        }

        public List<Zg4EqPreset> Delete(Zg4EqPreset selected)
        {
            var presets = Read();
            presets.RemoveAt(FindOriginal(presets, selected));
            Write(presets);
            return presets;
        }

        private static int FindOriginal(List<Zg4EqPreset> presets, Zg4EqPreset selected)
        {
            int index = presets.FindIndex(p => p.Name == selected.Name && p.Parameters.SequenceEqual(selected.Parameters));
            if (index < 0) throw new InvalidOperationException("预设已在其他窗口更新，请刷新后重试。");
            return index;
        }

        private void Write(List<Zg4EqPreset> presets)
        {
            string directory = Path.GetDirectoryName(path)!;
            Directory.CreateDirectory(directory);
            string temp = Path.Combine(directory, Path.GetRandomFileName());
            try
            {
                File.WriteAllBytes(temp, JsonSerializer.SerializeToUtf8Bytes(presets));
                File.Move(temp, path, overwrite: true);
            }
            finally
            {
                File.Delete(temp);
            }
        }
    }
}
