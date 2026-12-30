using System;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Windows.Forms;

[assembly: AssemblyTitle("小P 智行中控")]
[assembly: AssemblyDescription("P4-Jarvis OS · ESP32-P4 多模态 AI 中控桌面客户端")]
[assembly: AssemblyProduct("小P 智行中控 (P4-Jarvis OS)")]
[assembly: AssemblyCompany("Precision Vector")]
[assembly: AssemblyVersion("2.0.0.0")]
[assembly: AssemblyFileVersion("2.0.0.0")]

class XiaoPLauncher
{
    static string ResolveGatewayDir()
    {
        string baseDir = AppDomain.CurrentDomain.BaseDirectory;
        string desktopDir = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
        string envDir = Environment.GetEnvironmentVariable("XIAOP_GATEWAY_DIR");

        string[] candidates = new string[]
        {
            baseDir,
            envDir,
            Path.Combine(baseDir, @"pc_ai_gateway"),
            Path.Combine(baseDir, @"esp32-p4-ai-agent\pc_ai_gateway"),
            Path.Combine(baseDir, @"p4_jarvis\pc_ai_gateway"),
            Path.Combine(desktopDir, @"esp32-p4-ai-agent\pc_ai_gateway"),
            Path.Combine(desktopDir, @"p4_jarvis\pc_ai_gateway")
        };

        foreach (string dir in candidates)
        {
            try
            {
                if (!string.IsNullOrEmpty(dir) && File.Exists(Path.Combine(dir, "desktop_app.py")))
                {
                    return dir;
                }
            }
            catch { }
        }
        return null;
    }

    [STAThread]
    static void Main(string[] args)
    {
        try
        {
            string baseDir = ResolveGatewayDir();
            if (string.IsNullOrEmpty(baseDir))
            {
                MessageBox.Show(
                    "未找到小P网关目录 (pc_ai_gateway\\desktop_app.py)。\n请将本程序放在 pc_ai_gateway 目录下，或设置环境变量 XIAOP_GATEWAY_DIR。",
                    "小P 智行中控",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Error
                );
                return;
            }

            string script = Path.Combine(baseDir, "desktop_app.py");
            string pyw = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                @"Programs\Python\Python39\pythonw.exe"
            );
            if (!File.Exists(pyw)) pyw = "pythonw.exe";

            string extraArgs = (args != null && args.Length > 0) ? (" " + string.Join(" ", args)) : "";
            ProcessStartInfo psi = new ProcessStartInfo();
            psi.FileName = pyw;
            psi.Arguments = "\"" + script + "\"" + extraArgs;
            psi.WorkingDirectory = baseDir;
            psi.UseShellExecute = false;
            psi.CreateNoWindow = true;
            psi.EnvironmentVariables["PYTHONUTF8"] = "1";
            Process.Start(psi);
        }
        catch (Exception ex)
        {
            MessageBox.Show("启动小P智行中控失败:\n" + ex.Message, "小P 智行中控", MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
    }
}
