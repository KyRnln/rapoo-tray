using System;
using System.IO;
using System.Text;
using System.Threading.Tasks;

namespace BatteryMonitor.Services
{
    /// <summary>
    /// 托管层全量日志。
    /// 设计约束（与原生层 src/bm_log.h 保持一致）：
    ///   1. 不设文件大小上限；
    ///   2. 不做日志轮转；
    ///   3. 不丢弃任何一条记录（每条写完立即 Flush(true) 落盘，崩溃也不丢最后几行）；
    ///   4. 只追加，永不覆盖历史日志。
    /// 日志位置：%LOCALAPPDATA%\BatteryMonitor\logs\managed.log
    /// 可用环境变量 BATTERYMONITOR_LOG_DIR 覆盖目录。
    /// </summary>
    public static class AppLog
    {
        private static readonly object s_lock = new object();
        private static FileStream? s_stream;
        private static string s_path = string.Empty;
        private static bool s_broken;

        public static string LogPath => s_path;

        /// <summary>
        /// 日志目录（app.log 与 managed.log 所在目录），供设置页"打开日志文件"等入口复用。
        /// </summary>
        public static string LogDirectory => ResolveLogDir();

        public static void Init(string component)
        {
            lock (s_lock)
            {
                if (s_stream != null) return;
                try
                {
                    string dir = ResolveLogDir();
                    Directory.CreateDirectory(dir);
                    s_path = Path.Combine(dir, "managed.log");

                    // 共享读写，允许外部工具（记事本 / tail）在程序运行时查看
                    s_stream = new FileStream(s_path, FileMode.Append, FileAccess.Write,
                        FileShare.ReadWrite | FileShare.Delete, 4096, FileOptions.WriteThrough);

                    WriteHeader(component);
                }
                catch (Exception ex)
                {
                    s_broken = true;
                    TryFallback(ex);
                }
            }
        }

        private static string ResolveLogDir()
        {
            string? overrideDir = Environment.GetEnvironmentVariable("BATTERYMONITOR_LOG_DIR");
            if (!string.IsNullOrWhiteSpace(overrideDir)) return overrideDir!;

            string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            if (string.IsNullOrEmpty(localAppData))
            {
                localAppData = Path.GetTempPath();
            }
            return Path.Combine(localAppData, "BatteryMonitor", "logs");
        }

        private static void WriteHeader(string component)
        {
            var sb = new StringBuilder();
            sb.AppendLine();
            sb.AppendLine("================================================================");
            sb.Append("  BatteryMonitor 托管层日志启动  ");
            sb.AppendLine(DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff"));
            sb.AppendLine("----------------------------------------------------------------");
            sb.Append("组件        : ").AppendLine(component);
            sb.Append("日志文件    : ").AppendLine(s_path);
            sb.Append("进程映像    : ").AppendLine(Environment.ProcessPath ?? "(unknown)");
            sb.Append("进程 Id     : ").AppendLine(Environment.ProcessId.ToString());
            sb.Append("64 位进程   : ").AppendLine(Environment.Is64BitProcess.ToString());
            sb.Append("工作目录    : ").AppendLine(Directory.GetCurrentDirectory());
            sb.Append("运行时      : ").AppendLine(Environment.Version.ToString());
            sb.Append("操作系统    : ").AppendLine(Environment.OSVersion.VersionString);
            sb.Append("计算机名    : ").AppendLine(Environment.MachineName);
            sb.Append("用户名      : ").AppendLine(Environment.UserName);
            sb.Append("CLR 命令行  : ").AppendLine(Environment.CommandLine);
            sb.AppendLine("================================================================");
            RawWrite(sb.ToString());
        }

        public static void Trace(string tag, string message) => Write("TRACE", tag, message, null);
        public static void Debug(string tag, string message) => Write("DEBUG", tag, message, null);
        public static void Info(string tag, string message) => Write("INFO ", tag, message, null);
        public static void Warn(string tag, string message) => Write("WARN ", tag, message, null);
        public static void Error(string tag, string message) => Write("ERROR", tag, message, null);
        public static void Error(string tag, string message, Exception? ex) => Write("ERROR", tag, message, ex);
        public static void Fatal(string tag, string message, Exception? ex) => Write("FATAL", tag, message, ex);

        public static void Write(string level, string tag, string message, Exception? ex)
        {
            if (s_broken) return;
            string line = string.Format("{0:yyyy-MM-dd HH:mm:ss.fff} [{1}] [{2}] {3}",
                DateTime.Now, level, tag, message);
            if (ex != null)
            {
                line += Environment.NewLine + "        异常: " + ex.GetType().FullName
                     + ": " + ex.Message
                     + Environment.NewLine + "        堆栈: " + (ex.StackTrace ?? "(无)");
                if (ex.InnerException != null)
                {
                    line += Environment.NewLine + "        内部异常: "
                         + ex.InnerException.GetType().FullName + ": " + ex.InnerException.Message
                         + Environment.NewLine + "        内部堆栈: "
                         + (ex.InnerException.StackTrace ?? "(无)");
                }
            }
            RawWrite(line + Environment.NewLine);
        }

        private static void RawWrite(string text)
        {
            lock (s_lock)
            {
                if (s_stream == null || s_broken) return;
                try
                {
                    byte[] bytes = Encoding.UTF8.GetBytes(text);
                    s_stream.Write(bytes, 0, bytes.Length);
                    s_stream.Flush(true);   // 立即落盘：崩溃时不丢日志
                }
                catch (Exception ex)
                {
                    s_broken = true;
                    TryFallback(ex);
                }
            }
        }

        private static void TryFallback(Exception ex)
        {
            try
            {
                string fallback = Path.Combine(Path.GetTempPath(), "BatteryMonitor-managed-fallback.log");
                File.AppendAllText(fallback,
                    DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff") + " 日志写入失败: " + ex + Environment.NewLine,
                    Encoding.UTF8);
            }
            catch { }
        }

        /// <summary>
        /// 安装全局异常兜底，确保任何未捕获异常都被记录。
        /// </summary>
        public static void InstallGlobalHandlers()
        {
            AppDomain.CurrentDomain.UnhandledException += (s, e) =>
            {
                var ex = e.ExceptionObject as Exception;
                Fatal("APPDOMAIN", "AppDomain 未处理异常 即将终止进程 IsTerminating=" + e.IsTerminating, ex);
            };

            AppDomain.CurrentDomain.FirstChanceException += (s, e) =>
            {
                // 首轮异常可能被业务代码 catch 掉，仍全量记录便于回溯
                Debug("FIRSTCHANCE", e.Exception.GetType().FullName + ": " + e.Exception.Message
                    + " 堆栈: " + (e.Exception.StackTrace ?? "(无)"));
            };

            TaskScheduler.UnobservedTaskException += (s, e) =>
            {
                Error("TASK", "未观察的任务异常", e.Exception);
                e.SetObserved();
            };

            AppDomain.CurrentDomain.ProcessExit += (s, e) =>
            {
                Info("PROCESS", "进程退出事件 ProcessExit 触发");
                Shutdown("ProcessExit");
            };

            AppDomain.CurrentDomain.DomainUnload += (s, e) =>
            {
                Info("PROCESS", "AppDomain 卸载");
                Shutdown("DomainUnload");
            };
        }

        public static void Shutdown(string reason)
        {
            lock (s_lock)
            {
                if (s_stream == null) return;
                try
                {
                    RawWrite(string.Format("{0:yyyy-MM-dd HH:mm:ss.fff} [INFO ] [APP    ] 日志关闭 原因={1}{2}",
                        DateTime.Now, reason, Environment.NewLine));
                    s_stream.Flush(true);
                    s_stream.Dispose();
                }
                catch { }
                finally
                {
                    s_stream = null;
                }
            }
        }
    }
}
