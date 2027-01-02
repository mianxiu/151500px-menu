# Pointer extension for vm-guest-menu-probe. Load only on the isolated QA desktop.
if($env:COMPUTERNAME -ne 'PS-QA-22' -or (Get-Process -Id $PID).SessionId -ne 1){throw 'Unexpected desktop'}
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Threading;
using System.Diagnostics;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Text;

public static class QaPointer {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT rect);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr arg);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder b,int size);
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(Point pt);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x,int y);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint MapVirtualKey(uint virtualKey,uint mapping);
    [DllImport("user32.dll")] static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);

    static string ClassName(IntPtr h) {
        var sb = new StringBuilder(128); GetClassName(h, sb, 128); return sb.ToString();
    }
    static int Owner(IntPtr h) { int pid; GetWindowThreadProcessId(h,out pid); return pid; }
    public static IntPtr FindLayersList(IntPtr root) {
        IntPtr list = IntPtr.Zero;
        EnumChildWindows(root, (child, lp) => {
            if (IsWindowVisible(child) && ClassName(child) == "PSViewC" && GetDlgCtrlID(child) == 0 && ClassName(GetParent(child)) == "OWL.Palette") {
                EnumChildWindows(GetParent(child), (c, lp2) => {
                    int id = GetDlgCtrlID(c);
                    if (ClassName(c) == "Edit" && (id == 6093 || id == 6097 || id == 6092 || id == 6037 || id == 6038)) {
                        list = child;
                    }
                    return list == IntPtr.Zero;
                }, IntPtr.Zero);
            }
            return list == IntPtr.Zero;
        }, IntPtr.Zero);
        return list;
    }
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc fn,IntPtr data);
    [DllImport("user32.dll")] static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr h,ref Point p);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr hwnd,uint msg,IntPtr w,IntPtr l,uint mode,uint ms,out IntPtr res);
    static int ps,menu,gradient;
    public static void BindGradient(int pid){
        if(!MatchHost(pid,"151500px-menu") || Process.GetProcessById(pid).MainModule.FileName!=Process.GetProcessById(menu).MainModule.FileName)
            throw new Exception("Unexpected gradient process");
        gradient=pid;
    }
    static bool MenuOwner(int owner){return owner==menu || (gradient!=0 && owner==gradient);}
    static IntPtr main,root;
    static Process isolatedPS;
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr GetPropW(IntPtr hwnd,string name);
    // Baseline for the same Photoshop session after the product has exited.
    // Do not accept a hidden menu or an attached input controller as offline.
    public static void BindPhotoshopOnly(IntPtr photoshop,int psPid){
        if(Environment.MachineName!="PS-QA-22" || !MatchHost(psPid,"Photoshop")
            || Owner(photoshop)!=psPid || GetForegroundWindow()!=photoshop
            || Process.GetProcessesByName("151500px-menu").Length!=0
            || GetPropW(photoshop,"PhotoshopMenu.InputContext.Window.v1")!=IntPtr.Zero)
            throw new Exception("Photoshop baseline is not isolated");
        var p=Process.GetProcessById(psPid);
        if(p.MainWindowHandle!=photoshop || !p.MainModule.FileName.StartsWith(
            @"C:\Program Files\Adobe\Adobe Photoshop 20",StringComparison.OrdinalIgnoreCase))
            throw new Exception("Wrong Photoshop main window");
        isolatedPS=p;ps=psPid;main=photoshop;menu=gradient=0;root=IntPtr.Zero;
    }
    public static void Bind(IntPtr photoshop,int psPid,IntPtr menuWindow,int menuPid){
        if(Environment.MachineName!="PS-QA-22" || !MatchHost(psPid,"Photoshop") || !MatchHost(menuPid,"151500px-menu")
            || Owner(photoshop)!=psPid || Owner(menuWindow)!=menuPid)throw new Exception("Wrong QA desktop");
        isolatedPS=null;ps=psPid;menu=menuPid;main=photoshop;root=menuWindow;
    }
    static bool MatchHost(int id,string name){
        var p=Process.GetProcessById(id);
        return p.SessionId==1 && p.ProcessName==name;
    }
    static void Focus(){
        if(isolatedPS!=null){
            if(isolatedPS.HasExited || Owner(main)!=ps || GetForegroundWindow()!=main ||
               GetPropW(main,"PhotoshopMenu.InputContext.Window.v1")!=IntPtr.Zero)
                throw new Exception("Lost isolated Photoshop foreground");
            return;
        }
        int owner=Owner(GetForegroundWindow());
        if(ps<=0 || menu<=0 || Owner(main)!=ps || Owner(root)!=menu || (owner!=ps && !MenuOwner(owner)))
            throw new Exception("Foreground or QA process changed");
    }
    public static void Key(byte code,bool down){
        if(down)Focus();
        // Tool rollover tests are restricted to the verified Photoshop main
        // window. Never send a tool shortcut to a menu or gradient editor.
        bool tool="ABCEGIJKLMOPSTUVWY".IndexOf((char)code)>=0;
        if(isolatedPS!=null && !tool)throw new Exception("Baseline only allows tool keys");
        if(tool && down && GetForegroundWindow()!=main)throw new Exception("Lost Photoshop focus");
        if(!tool && code!=9 && code!=27 && code!=70 && code!=90 && code!=32 && code!=82 && code!=20)
            throw new Exception("Not an acceptance key");
        keybd_event(code,(byte)MapVirtualKey(code,0),down?0u:2u,UIntPtr.Zero);
    }
    public static void Tap(byte code){
        Key(code,true);try{Thread.Sleep(54);}finally{Key(code,false);}
    }
    public static void Layers(){
        Focus();
        RECT r; var h=FindLayersList(main);
        // A detached Layers palette lives under a separate Photoshop window.
        if(h==IntPtr.Zero){
            EnumWindows(delegate(IntPtr w,IntPtr l){
                if(w!=main && Owner(w)==ps && IsWindowVisible(w)){
                    var candidate=FindLayersList(w);
                    if(candidate!=IntPtr.Zero){
                        if(h!=IntPtr.Zero && h!=candidate){h=IntPtr.Zero;return false;}
                        h=candidate;
                    }
                }
                return true;
            },IntPtr.Zero);
        }
        if(h==IntPtr.Zero||Owner(h)!=ps||!GetWindowRect(h,out r))throw new Exception("Missing layer list");
        var pt=new Point((r.Left+r.Right)/2,(r.Top+r.Bottom)/2);
        if(WindowFromPoint(pt)!=h||Owner(h)!=ps||!SetCursorPos(pt.X,pt.Y))throw new Exception("Layer list obscured");
    }
    static int Corner(IntPtr h,int id,int side){
        IntPtr res;
        if(!MenuOwner(Owner(h)) || SendMessageTimeout(h,0x8000+38,(IntPtr)id,(IntPtr)side,2,120,out res)==IntPtr.Zero)return 0;
        return res.ToInt32();
    }
    public static int[] Bounds(int id){
        int[] area=null;
        EnumWindows(delegate(IntPtr h,IntPtr unused){
            if(!IsWindowVisible(h)||!MenuOwner(Owner(h)))return true;
            var a=Corner(h,id,0);var b=Corner(h,id,1);
            if(a==0||b==0)return true;
            var p=new Point((short)a,(short)(a>>16));var q=new Point((short)b,(short)(b>>16));
            // The pie host draws in workspace coordinates. The independent
            // gradient window returns client coordinates for its own rails.
            if(q.X<=p.X||q.Y<=p.Y)return true;
            if(id>=3 && id<=16 && (!ClientToScreen(h,ref p)||!ClientToScreen(h,ref q)))return true;
            area=new int[]{p.X,p.Y,q.X,q.Y,h.ToInt32()};return false;
        },IntPtr.Zero);
        return area;
    }
    public static void Move(int x,int y,bool canvas){
        Focus();
        var point=new Point(x,y);var owner=Owner(WindowFromPoint(point));
        if(isolatedPS!=null && (!canvas || owner!=ps))throw new Exception("Expected Photoshop canvas");
        if(!MenuOwner(owner) && (!canvas || owner!=ps))throw new Exception("Unexpected pointer target: "+owner);
        if(!SetCursorPos(x,y))throw new Exception("Pointer unavailable");
    }
    // Query the actual rendered row on every click. The selected row is
    // reported separately so a missed press cannot silently advance a test.
    public static int SelectStyle(int row,int editor){
        if(row<0 || row>=10 || gradient<=0)throw new Exception("Invalid gradient row");
        var rect=Bounds(6+row);
        if(rect==null || rect[4]!=editor)throw new Exception("Style row is not visible: "+row);
        var pt=new Point((rect[0]+rect[2])/2,(rect[1]+rect[3])/2);
        if(Owner(WindowFromPoint(pt))!=gradient)throw new Exception("Style row obscured");
        var watch=Stopwatch.StartNew();
        Move(pt.X,pt.Y,false);Thread.Sleep(20);Focus();
        if(Owner(WindowFromPoint(pt))!=gradient)throw new Exception("Style target changed");
        mouse_event(2,0,0,0,UIntPtr.Zero);
        try{Thread.Sleep(35);}finally{mouse_event(4,0,0,0,UIntPtr.Zero);}
        do{
            Thread.Sleep(12);Focus();
            var active=Bounds(16);
            if(active!=null && active[4]==editor && active[0]<=pt.X && pt.X<active[2] &&
                active[1]<=pt.Y && pt.Y<active[3])return (int)watch.ElapsedMilliseconds;
        }while(watch.ElapsedMilliseconds<1300);
        throw new Exception("Style selection unconfirmed: "+row);
    }
    public static void Drag(int x,int y,int x2,int y2,bool canvas){
        Drag(x,y,x2,y2,canvas,false);
    }
    public static void Drag(int x,int y,int x2,int y2,bool canvas,bool fast){
        Drag(x,y,x2,y2,canvas,fast,null);
    }
    public static void Drag(int x,int y,int x2,int y2,bool canvas,bool fast,Action onGrab){
        Move(x,y,canvas);
        Thread.Sleep(115); Focus();
        int owner=Owner(WindowFromPoint(new Point(x,y)));
        if(!MenuOwner(owner) && (!canvas || owner!=ps))throw new Exception("Drag target changed");
        if(onGrab!=null && (canvas || owner!=gradient))throw new Exception("Expected the gradient editor");
        mouse_event(2,0,0,0,UIntPtr.Zero);
        try{
            Thread.Sleep(fast?30:110);
            if(onGrab!=null){
                Focus();
                onGrab();
                Focus();
                if(Owner(WindowFromPoint(new Point(x,y)))!=gradient)return;
            }
            for(int i=1;i<=10;i++){
                int px=x+(x2-x)*i/10, py=y+(y2-y)*i/10;
                // A rejected stale target may close the editor mid-drag.
                // Release immediately instead of continuing on the document.
                if(onGrab!=null){
                    Focus();
                    if(Owner(WindowFromPoint(new Point(px,py)))!=gradient)return;
                    if(!SetCursorPos(px,py))throw new Exception("Pointer unavailable");
                }else Move(px,py,canvas);
                Thread.Sleep(fast?10:70);
            }
        }finally{mouse_event(4,0,0,0,UIntPtr.Zero);}
    }
}
'@
