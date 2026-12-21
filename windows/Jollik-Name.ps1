param([switch]$Undo)
$ErrorActionPreference = 'Stop'
$root = 'HKLM:\SYSTEM\CurrentControlSet\Enum\USB'
$board = Get-ItemProperty -LiteralPath "$root\VID_303A&PID_1001\44:BD:8D:EC:B8:B8"
if (!$board.ContainerID) {throw 'Не удалось определить контейнер устройства.'}
$ports = @(Get-ChildItem -LiteralPath "$root\VID_303A&PID_1001&MI_00" | ForEach-Object {
    $dev=Get-ItemProperty -LiteralPath $_.PSPath
    if ($dev.ContainerID -eq $board.ContainerID -and $dev.Service -eq 'usbser') { $dev }
})
if ($ports.Count -ne 1) {throw 'Не найден единственный COM-порт Джолика.'}
$dev=$ports[0]
$port=(Get-ItemProperty -LiteralPath ($dev.PSPath+'\Device Parameters')).PortName
if ($port -notmatch '^COM[0-9]+$' -or $port -notin [System.IO.Ports.SerialPort]::GetPortNames()) {throw 'Подключите Джолика по USB.'}
$name="Джолик ($port)"
$old="Устройство с последовательным интерфейсом USB ($port)"
if ($Undo) {$name=$old}
if ($dev.FriendlyName -eq $name) {Write-Host $name; return}
if ($dev.FriendlyName -notin @($old,"Джолик ($port)")) {throw 'У порта уже есть другое имя. Изменения не внесены.'}
if (-not ('JollySetup' -as [type])) {
Add-Type -TypeDefinition @"
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
public static class JollySetup {
    [StructLayout(LayoutKind.Sequential)]
    struct Info { public int size; public Guid cls; public int devInst; public UIntPtr reserved; }
    [DllImport("setupapi.dll", SetLastError=true)]
    static extern IntPtr SetupDiCreateDeviceInfoList(IntPtr cls, IntPtr parent);
    [DllImport("setupapi.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern bool SetupDiOpenDeviceInfoW(IntPtr set, string id, IntPtr parent, uint flags, ref Info item);
    [DllImport("setupapi.dll", SetLastError=true)]
    static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr set, ref Info item, uint prop, byte[] bytes, uint size);
    [DllImport("setupapi.dll")]
    static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
    public static void Rename(string id, string name) {
        IntPtr set=SetupDiCreateDeviceInfoList(IntPtr.Zero,IntPtr.Zero);
        if (set==new IntPtr(-1)) throw new Win32Exception(Marshal.GetLastWin32Error());
        try {
            Info i=new Info(); i.size=Marshal.SizeOf(typeof(Info));
            if(!SetupDiOpenDeviceInfoW(set,id,IntPtr.Zero,0,ref i)) throw new Win32Exception(Marshal.GetLastWin32Error());
            byte[] data=Encoding.Unicode.GetBytes(name+"\0");
            if(!SetupDiSetDeviceRegistryPropertyW(set,ref i,12,data,(uint)data.Length)) throw new Win32Exception(Marshal.GetLastWin32Error());
        } finally {SetupDiDestroyDeviceInfoList(set);}
    }
}
"@
}
Write-Host "COM-порт: $($dev.FriendlyName) -> $name"
[JollySetup]::Rename("USB\VID_303A&PID_1001&MI_00\$($dev.PSChildName)",$name)
if ((Get-ItemProperty -LiteralPath $dev.PSPath).FriendlyName -ne $name) {throw 'Windows не подтвердила смену имени.'}
Write-Host 'Готово.'
