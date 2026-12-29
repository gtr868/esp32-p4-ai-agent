using System;
using System.Diagnostics;
using System.IO;
using System.Windows.Forms;

class XiaoPLauncher
{
    [STAThread]
    static void Main()
    {
        try
        {
            string baseDir = AppDomain.CurrentDomain.BaseDirectory;
            string script = Path.Combine(baseDir, "desktop_app.py");
            string pyw = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                @"Programs\Python\Python39\pythonw.exe"
            );
            if (!File.Exists(pyw)) pyw = "pythonw.exe";

            ProcessStartInfo psi = new ProcessStartInfo();
            psi.FileName = pyw;
            psi.Arguments = "\"" + script + "\"";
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
