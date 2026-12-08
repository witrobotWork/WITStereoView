using System;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;

static class Launcher
{
    const string Version = "0.8.3-debug";
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern int MessageBoxW(IntPtr hWnd, string text, string caption, uint type);

    [STAThread]
    static void Main(string[] args)
    {
        try
        {
            string root = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "WITStereoView", Version);
            string exe = Path.Combine(root, "WITStereoView.exe");
            string marker = Path.Combine(root, ".extracted");
            if (!File.Exists(marker) || !File.Exists(exe))
            {
                Directory.CreateDirectory(root);
                Stream res = Assembly.GetExecutingAssembly().GetManifestResourceStream("payload.zip");
                if (res == null) throw new InvalidOperationException("payload missing");
                MemoryStream ms = new MemoryStream();
                res.CopyTo(ms);
                ms.Position = 0;
                using (ZipArchive zip = new ZipArchive(ms, ZipArchiveMode.Read))
                {
                    foreach (ZipArchiveEntry entry in zip.Entries)
                    {
                        string name = entry.FullName.Replace('/', Path.DirectorySeparatorChar);
                        if (name.EndsWith(Path.DirectorySeparatorChar.ToString())) continue;
                        string dest = Path.Combine(root, name);
                        string dir = Path.GetDirectoryName(dest);
                        if (!String.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
                        entry.ExtractToFile(dest, true);
                    }
                }
                File.WriteAllText(marker, DateTime.UtcNow.ToString("o"));
            }
            ProcessStartInfo psi = new ProcessStartInfo(exe);
            psi.WorkingDirectory = root;
            psi.UseShellExecute = false;
            StringBuilder sb = new StringBuilder();
            foreach (string a in args)
            {
                if (sb.Length > 0) sb.Append(' ');
                sb.Append('"').Append(a.Replace("\"", "\\\"")).Append('"');
            }
            psi.Arguments = sb.ToString();
            Process.Start(psi);
        }
        catch (Exception ex)
        {
            MessageBoxW(IntPtr.Zero, ex.Message + Environment.NewLine + ex.StackTrace, "WITStereoView (debug) 启动失败", 0x10);
        }
    }
}
