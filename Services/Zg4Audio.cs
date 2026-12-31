using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;

namespace BatteryMonitor.Services
{
    public static class Zg4Audio
    {
        // 音量单位为百分比。端点缺失、无法读取或匹配不唯一时，对应字段为 null。
        public readonly record struct State(int? PlaybackVolume, bool? PlaybackMuted, int? MicrophoneVolume,
            bool? MicrophoneMonitor);

        public static State Read(string deviceId)
        {
            var playback = WithEndpoint(deviceId, DataFlow.Render, endpoint => WithVolume(endpoint, ReadPlayback));
            var capture = WithEndpoint(deviceId, DataFlow.Capture, endpoint =>
                (Volume: WithVolume(endpoint, ReadPercent), Monitor: ReadMonitor(endpoint)));
            return new State(playback.Volume, playback.Muted, capture.Volume, capture.Monitor);
        }

        public static bool SetPlaybackVolume(string deviceId, int percent) =>
            SetVolume(deviceId, DataFlow.Render, percent);

        public static bool SetMicrophoneVolume(string deviceId, int percent) =>
            SetVolume(deviceId, DataFlow.Capture, percent);

        public static bool SetPlaybackMuted(string deviceId, bool muted) =>
            WithEndpoint(deviceId, DataFlow.Render, endpoint =>
                WithVolume(endpoint, volume => volume.SetMute(muted, IntPtr.Zero) >= 0));

        public static bool SetMicrophoneMonitor(string deviceId, bool enabled) =>
            WithEndpoint(deviceId, DataFlow.Capture, endpoint => WriteMonitor(endpoint, enabled));

        // 无法直接设置“侦听此设备”时，提供 Windows 录音设备属性页入口。
        public static bool OpenRecordingSettings()
        {
            try
            {
                using var process = Process.Start(Path.Combine(Environment.SystemDirectory, "control.exe"), "mmsys.cpl,,1");
                return process != null;
            }
            catch (Win32Exception)
            {
                return false;
            }
        }

        private static (int? Volume, bool? Muted) ReadPlayback(IAudioEndpointVolume volume)
        {
            bool? muted = volume.GetMute(out bool mute) >= 0 ? mute : null;
            return (ReadPercent(volume), muted);
        }

        private static int? ReadPercent(IAudioEndpointVolume volume)
        {
            if (volume.GetMasterVolumeLevelScalar(out float scalar) < 0) return null;
            return (int)MathF.Round(scalar * 100, MidpointRounding.AwayFromZero);
        }

        private static bool SetVolume(string deviceId, DataFlow flow, int percent) =>
            percent is >= 0 and <= 100 && WithEndpoint(deviceId, flow, endpoint =>
                WithVolume(endpoint, volume => volume.SetMasterVolumeLevelScalar(percent / 100f, IntPtr.Zero) >= 0));

        private static T? WithVolume<T>(IMMDevice endpoint, Func<IAudioEndpointVolume, T> action)
        {
            const uint ClsctxAll = 0x17;
            Guid iid = typeof(IAudioEndpointVolume).GUID;
            if (endpoint.Activate(in iid, ClsctxAll, IntPtr.Zero, out IAudioEndpointVolume volume) < 0) return default;
            try
            {
                return action(volume);
            }
            finally
            {
                Release(volume);
            }
        }

        private static bool? ReadMonitor(IMMDevice endpoint)
        {
            if (endpoint.OpenPropertyStore(StgmRead, out IPropertyStore store) < 0) return null;
            PropVariant value = default;
            try
            {
                if (store.GetValue(in ListenToThisDevice, out value) < 0) return null;
                return (VarEnum)value.Type switch
                {
                    VarEnum.VT_EMPTY => false,
                    VarEnum.VT_BOOL => value.Boolean == -1,
                    _ => null
                };
            }
            finally
            {
                PropVariantClear(ref value);
                Release(store);
            }
        }

        private static bool WriteMonitor(IMMDevice endpoint, bool enabled)
        {
            const uint StgmReadWrite = 2;
            if (endpoint.OpenPropertyStore(StgmReadWrite, out IPropertyStore store) < 0) return false;
            var value = new PropVariant
            {
                Type = (ushort)VarEnum.VT_BOOL,
                Boolean = enabled ? (short)-1 : (short)0
            };
            try
            {
                if (store.SetValue(in ListenToThisDevice, in value) < 0 || store.Commit() < 0) return false;
            }
            finally
            {
                PropVariantClear(ref value);
                Release(store);
            }
            // 重新打开只读属性存储，核实提交后的实际状态。
            return ReadMonitor(endpoint) == enabled;
        }

        private static T? WithEndpoint<T>(string deviceId, DataFlow flow, Func<IMMDevice, T> action)
        {
            // 调用方先用 NativeCore.RapooCore_IsZg4 确认型号。对应 device_manager.cpp 的 EXT_ + GuidToString。
            if (deviceId is not { Length: 40 } || !deviceId.StartsWith("EXT_", StringComparison.OrdinalIgnoreCase) ||
                !Guid.TryParseExact(deviceId.AsSpan(4), "D", out Guid container) || container == Guid.Empty)
                return default;

            const uint DeviceStateActive = 1;
            IMMDeviceEnumerator? enumerator = null;
            IMMDeviceCollection? collection = null;
            IMMDevice? selected = null;
            try
            {
                enumerator = (IMMDeviceEnumerator)new MMDeviceEnumerator();
                if (enumerator.EnumAudioEndpoints(flow, DeviceStateActive, out collection) < 0 ||
                    collection.GetCount(out uint count) < 0) return default;
                for (uint i = 0; i < count; i++)
                {
                    if (collection.Item(i, out IMMDevice? endpoint) < 0) return default;
                    try
                    {
                        if (!MatchesContainer(endpoint, container)) continue;
                        // 一个容器在同一方向暴露多个活动端点时，无法仅凭容器 ID 区分。
                        if (selected != null) return default;
                        selected = endpoint;
                        endpoint = null; // selected 持有引用直到本次操作完成。
                    }
                    finally
                    {
                        Release(endpoint);
                    }
                }

                return selected == null ? default : action(selected);
            }
            catch (Exception ex) when (ex is COMException or UnauthorizedAccessException or InvalidCastException)
            {
                // 热插拔或音频服务重启可能使刚才枚举的端点失效。
                return default;
            }
            finally
            {
                Release(selected);
                Release(collection);
                Release(enumerator);
            }
        }

        private static void Release(object? comObject)
        {
            if (comObject != null) Marshal.ReleaseComObject(comObject);
        }

        private static bool MatchesContainer(IMMDevice endpoint, Guid container)
        {
            if (endpoint.OpenPropertyStore(StgmRead, out IPropertyStore store) < 0) return false;
            PropVariant value = default;
            try
            {
                return store.GetValue(in DeviceContainerId, out value) >= 0 &&
                    value.Type == (ushort)VarEnum.VT_CLSID && value.Pointer != IntPtr.Zero &&
                    Marshal.PtrToStructure<Guid>(value.Pointer) == container;
            }
            finally
            {
                PropVariantClear(ref value);
                Release(store);
            }
        }

        private enum DataFlow { Render, Capture }

        [StructLayout(LayoutKind.Sequential)]
        private readonly struct PropertyKey(Guid formatId, uint propertyId)
        {
            public readonly Guid FormatId = formatId;
            public readonly uint PropertyId = propertyId;
        }

        private const uint StgmRead = 0;
        private static readonly PropertyKey DeviceContainerId = new(new Guid("8C7ED206-3F8A-4827-B3AB-AE9E1FAEFC6C"), 2);
        // cs_protocol_plugin.dll 的侦听属性键（RVA 0x23660），仅用于已匹配的录音端点。
        private static readonly PropertyKey ListenToThisDevice = new(new Guid("24DBB0FC-9311-4B3D-9CF0-18FF155639D4"), 1);

        // Windows x64 PROPVARIANT，VT_CLSID 的 puuid 由 PropVariantClear 释放。
        [StructLayout(LayoutKind.Explicit, Size = 24)]
        private struct PropVariant
        {
            [FieldOffset(0)] public ushort Type;
            [FieldOffset(8)] public IntPtr Pointer;
            [FieldOffset(8)] public short Boolean;
        }

        [DllImport("ole32.dll")]
        private static extern int PropVariantClear(ref PropVariant value);

        [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
        private class MMDeviceEnumerator { }

        [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDeviceEnumerator
        {
            [PreserveSig] int EnumAudioEndpoints(DataFlow flow, uint stateMask, out IMMDeviceCollection endpoints);
        }

        [ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDeviceCollection
        {
            [PreserveSig] int GetCount(out uint count);
            [PreserveSig] int Item(uint index, out IMMDevice endpoint);
        }

        [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDevice
        {
            [PreserveSig] int Activate(in Guid iid, uint context, IntPtr activationParams, out IAudioEndpointVolume volume);
            [PreserveSig] int OpenPropertyStore(uint access, out IPropertyStore store);
        }

        [ComImport, Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IPropertyStore
        {
            void GetCount(out uint count);
            void GetAt(uint index, out PropertyKey key);
            [PreserveSig] int GetValue(in PropertyKey key, out PropVariant value);
            [PreserveSig] int SetValue(in PropertyKey key, in PropVariant value);
            [PreserveSig] int Commit();
        }

        // COM vtable 顺序须与 endpointvolume.h 一致，包括未调用的方法。
        [ComImport, Guid("5CDF2C82-841E-4546-9722-0CF74078229A"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IAudioEndpointVolume
        {
            void RegisterControlChangeNotify(IntPtr callback);
            void UnregisterControlChangeNotify(IntPtr callback);
            void GetChannelCount(out uint channels);
            void SetMasterVolumeLevel(float decibels, IntPtr context);
            [PreserveSig] int SetMasterVolumeLevelScalar(float scalar, IntPtr context);
            void GetMasterVolumeLevel(out float decibels);
            [PreserveSig] int GetMasterVolumeLevelScalar(out float scalar);
            void SetChannelVolumeLevel(uint channel, float decibels, IntPtr context);
            void SetChannelVolumeLevelScalar(uint channel, float scalar, IntPtr context);
            void GetChannelVolumeLevel(uint channel, out float decibels);
            void GetChannelVolumeLevelScalar(uint channel, out float scalar);
            [PreserveSig] int SetMute([MarshalAs(UnmanagedType.Bool)] bool muted, IntPtr context);
            [PreserveSig] int GetMute([MarshalAs(UnmanagedType.Bool)] out bool muted);
        }
    }
}
