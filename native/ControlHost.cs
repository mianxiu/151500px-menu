using System;
using System.Collections;
using System.Collections.Generic;
using Microsoft.Win32.SafeHandles;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;
using Map = System.Collections.Generic.Dictionary<string, object>;

sealed partial class ControlHost : Form
{
    const string WindowTitle = "151500px-menu — 后台管理";
    readonly ControlClient client;
    readonly SafeWaitHandle parent;
    readonly int backendPid;
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(int pid);
    [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam);
    [DllImport("kernel32.dll",SetLastError=true)] static extern SafeWaitHandle OpenProcess(uint access,bool inherit,int pid);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(SafeWaitHandle handle,uint milliseconds);
    readonly Timer timer = new Timer { Interval = 2500 };
    readonly Panel pages = new Panel { Dock = DockStyle.Fill };
    readonly Label notice = new Label { Dock = DockStyle.Bottom, Height = 30, Padding = new Padding(8,5,8,0), AutoEllipsis = true };
    readonly Dictionary<string,TextBox> reports = new Dictionary<string,TextBox>();
    readonly Dictionary<string,Control> settingsFields = new Dictionary<string,Control>();
    readonly Dictionary<string,string> translations;
    readonly HashSet<string> edited = new HashSet<string>();
    readonly Dictionary<Control,Func<bool>> conditions = new Dictionary<Control,Func<bool>>();
    FlowLayoutPanel actions;
    TextBox photoshopPath;
    ComboBox diagnosticScope, testProfile, taskList, comVersions;
    CheckBox taskRaw;
    Map state = new Map();
    bool busy, reading, loading, english;
    string taskKey = "", packageToken, packageKind;
    Map packagePreview;
    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [STAThread]
    static int Main(string[] args)
    {
        if (args.Length==1 && args[0]=="--self-test") return SelfTest();
        if (args.Length==1 && args[0]=="--table-glyphs") return TableGlyphs.Run(null);
        if (args.Length==1 && args[0]=="--table-glyphs-daemon") return TableGlyphs.RunDaemon();
        if (args.Length==2 && args[0]=="--text-glyphs") return TableGlyphs.Run(args[1]);
        Uri address; int pid;
        if (args.Length != 2 || !Uri.TryCreate(args[0],UriKind.Absolute,out address) ||
            address.Scheme != "http" || address.Host != "127.0.0.1" || !int.TryParse(args[1],out pid)) return 2;
        SetProcessDpiAwarenessContext(new IntPtr(-4));
        Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
        using (var owner=OpenProcess(0x00100000,false,pid)) {
            if(owner.IsInvalid)return 2;
            using(var form=new ControlHost(address,pid,owner)) Application.Run(form);
        }
        return 0;
    }
    static int SelfTest()
    {
        try {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            using (var process=System.Diagnostics.Process.GetCurrentProcess())
            using (var owner=OpenProcess(0x00100000,false,process.Id))
            using (var form=new ControlHost(new Uri("http://127.0.0.1/"),process.Id,owner)) {
                if (owner.IsInvalid || form.translations.Count==0 || form.themes.Count!=4)
                    throw new InvalidDataException("Management resources or owner handle unavailable");
                form.state["settings"]=new Map { {"menu_width",640}, {"menu_height",480} };
                form.Build();
                form.TestPhotoshopAndUpdateState();
                form.TestTaskAndPackageState();
                foreach (var page in new[]{"overview","settings","plugins","updates"}) {
                    form.ShowSection(page);
                    if (form.currentPage!=page || !form.sections.ContainsKey(page) ||
                        !Equals(form.primaryLinks[page].Tag,"selected"))
                        throw new InvalidOperationException("Navigation failed: "+page);
                }
            }
            Console.WriteLine("ControlHost resources and navigation passed");
            return 0;
        } catch (Exception error) {
            Console.Error.WriteLine(error);
            return 1;
        }
    }
    protected override CreateParams CreateParams {
        get {
            var cp = base.CreateParams;
            cp.ExStyle |= 0x02000000; // WS_EX_COMPOSITED to prevent WinForms flicker on periodic refresh
            return cp;
        }
    }
    static void SetText(Control control, string text) { if (control != null && control.Text != text) control.Text = text; }
    ControlHost(Uri address,int pid,SafeWaitHandle owner)
    {
        DoubleBuffered = true;
        client = new ControlClient(address,pid); parent = owner; backendPid = pid;
        using (var resource = Assembly.GetExecutingAssembly().GetManifestResourceStream("management.en.json"))
        using (var reader = new StreamReader(resource,Encoding.UTF8))
            translations = client.Json.Deserialize<Dictionary<string,string>>(reader.ReadToEnd());
        Text = WindowTitle; Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
        Font = SystemFonts.MessageBoxFont; AutoScaleMode = AutoScaleMode.Dpi;
        MinimumSize = new Size(560,320); ClientSize = new Size(760,340);
        Load+=(s,e)=>{using(var g=CreateGraphics()){float factor=g.DpiX/96f;ClientSize=new Size((int)(760*factor),(int)(340*factor));MinimumSize=new Size((int)(550*factor),(int)(300*factor));} CenterToScreen();};
        StartPosition = FormStartPosition.CenterScreen; Controls.Add(pages); Controls.Add(notice); InitializeNavigation();
        Shown += async (s,e) => { await RefreshState(); timer.Start(); };
        timer.Tick += async (s,e) => {
            if (WaitForSingleObject(parent,0)!=258) { Close(); return; }
            if (WindowState != FormWindowState.Minimized) await RefreshState();
        };
        notice.TextChanged += (s,e) => notice.Visible = notice.Text.Length>0;
        notice.Visible=false;
    }
    protected override void Dispose(bool disposing)
    {
        if (disposing && !IsDisposed) { timer.Dispose(); client.Dispose(); if(headingFont!=null)headingFont.Dispose(); }
        base.Dispose(disposing);
    }
    string T(string key) { string value; return english && translations.TryGetValue(key,out value) ? value : key; }
    object Value(params string[] path) { return ControlClient.Get(state,path); }
    string S(params string[] path) { return Convert.ToString(Value(path)); }
    bool Flag(params string[] path) { return Equals(Value(path),true); }
    bool Uxp { get { return S("photoshop","execution_backend") == "uxp-local-files"; } }
    bool Idle { get { return !Flag("photoshop","busy") && !Flag("photoshop_start","active"); } }
    async Task RefreshState()
    {
        if (reading || busy || IsDisposed || Disposing) return;
        reading = true;
        try {
            var next = await client.Status();
            if (IsDisposed || Disposing || busy) return;
            bool lang = Convert.ToString(ControlClient.Get(next,"language")).StartsWith("en");
            bool rebuild = sections.Count == 0 || english != lang;
            state = next;
            if (rebuild && edited.Count == 0) { english = lang; Build(); }
            PaintState();
        } catch (Exception ex) { if (!IsDisposed) notice.Text = ex.Message; }
        finally { reading = false; }
    }
    async Task Act(Func<Task> work)
    {
        if (busy || IsDisposed) return;
        busy = true; UpdateButtons(); notice.Text = T("正在处理…");
        try { await work(); if (!IsDisposed && notice.Text == T("正在处理…")) notice.Text = T("操作完成"); }
        catch (Exception error) { if (!IsDisposed) notice.Text = error is OperationCanceledException ? T("响应超时，操作结果未知；请检查 Photoshop，避免重复执行") : error.Message; }
        finally { busy = false; }
        if (!IsDisposed) { UpdateButtons(); await RefreshState(); }
    }
    Panel Page(string key,string text)
    {
        var page = new Panel { Name = key, AccessibleName=T(text), Dock=DockStyle.Fill, Visible=false, Padding=new Padding(8) };
        pages.Controls.Add(page); sections.Add(key,page);
        actions = new FlowLayoutPanel { Dock=DockStyle.Top, AutoSize=true, Padding=new Padding(0,0,0,4) };
        var report = new TextBox { Dock=DockStyle.Fill, Multiline=true, ReadOnly=true, ScrollBars=ScrollBars.Vertical, BorderStyle=BorderStyle.FixedSingle };
        reports[key]=report; page.Controls.Add(report); page.Controls.Add(actions);
        return page;
    }
    void Button(string text,Func<Task> click,Func<bool> when = null)
    {
        var button = new Button { Text=T(text), AutoSize=true, UseVisualStyleBackColor=true };
        if (when != null) conditions[button]=when;
        else conditions[button]=()=>true;
        button.Click += async (s,e)=>await Act(click);
        actions.Controls.Add(button);
    }
    void Command(string text,string action,Func<bool> when=null,Func<object> args=null)
    {
        Button(text,async ()=>{
            var value=await client.Call(action,args==null?null:args());
            if (!IsDisposed && value.ContainsKey("message")) notice.Text=Convert.ToString(value["message"]);
        },when);
    }
    void Toggle(string text,string action,params string[] path)
    {
        Button(text,async ()=>{ await client.Call(action,new {enabled=!Flag(path)}); });
    }
    ComboBox Select(string caption,params string[] items)
    {
        actions.Controls.Add(new Label { AutoSize=true, Text=T(caption), Margin=new Padding(4,9,0,0) });
        var box=new ComboBox { DropDownStyle=ComboBoxStyle.DropDownList,Width=130 };
        box.Items.AddRange(items.Select(T).ToArray()); if (items.Length>0) box.SelectedIndex=0;
        actions.Controls.Add(box); return box;
    }
    void UpdateButtons() { foreach (var row in conditions) { bool next=!busy && row.Value(); if (row.Key.Enabled!=next) row.Key.Enabled=next; } }
    void Build()
    {
        loading=true;
        string selected=currentPage;
        bool redrawSuspended = IsHandleCreated && Visible;
        if (redrawSuspended) SendMessage(Handle, 0x000B, IntPtr.Zero, IntPtr.Zero); // WM_SETREDRAW = FALSE
        SuspendLayout();
        pages.SuspendLayout();
        try {
            foreach(var page in sections.Values)page.Dispose();
            sections.Clear();
            conditions.Clear(); reports.Clear(); settingsFields.Clear(); taskKey="";
            BuildOverview();
            SettingsPage();
            Page("plugins","组件安装");
            photoshopPath=new TextBox { Width=230,AccessibleName=T("Photoshop.exe 完整路径") };
            actions.Controls.Add(new Label {AutoSize=true,Text="Photoshop.exe",Margin=new Padding(4,8,2,0)});actions.Controls.Add(photoshopPath);
            Command("安装内置插件","uxp.install",()=>Idle && Uxp,()=>new {photoshop_exe=photoshopPath.Text});
            Button("启用 / 禁用",async()=>{await client.Call(Flag("uxp","enabled")?"uxp.disable":"uxp.enable");},()=>Idle && Uxp && Flag("uxp","installed"));
            Command("修复并启用加载登记","uxp.repair-registration",()=>Idle && Uxp && Flag("uxp","registration","needs_repair"));
            Command("应用插件名称语言","uxp.apply-language",()=>Idle && Uxp && Flag("uxp","language_pending"));
            Button("回退上次安装",async()=>{await client.Call(Uxp?"uxp.rollback":"plugin.rollback");},()=>Idle);
            Button("卸载",async()=>{await client.Call(Uxp?"uxp.uninstall":"plugin.uninstall");},()=>Idle);
            Toggle("切换 UXP 自动更新","uxp.auto","uxp_auto_update","enabled");
            Toggle("切换滤镜自动安装","filter.auto","filter_install","enabled");
            Command("授权安装滤镜","filter.authorize",()=>Idle);
            Toggle("切换画布组件自动安装","canvas.auto","canvas_install","enabled");
            Command("授权安装画布组件","canvas.authorize",()=>Idle && S("canvas_install","phase")=="permission");
            Command("卸载输入法服务（管理员）","input.service.remove",()=>Idle && Flag("input_service","registered"));
            Page("packages","离线安装包");
            Button("导入离线包",ImportPackage); Button("安装已核验的包",InstallPackage,()=>Idle && packageToken!=null);
            Button("导出安装包",async()=>{string path=SavePath("ZIP|*.zip","PhotoshopMenu.zip");if(path!=null)await client.ExportPackage(Uxp?"uxp":"plugins",path);});
            Command("检查脚本更新","plugin.check",()=>!Uxp && S("settings","update_url")!="");
            Button("下载并预览",async()=>RememberPackage("plugins",await client.Call("plugin.download")),()=>!Uxp);
            Page("com","Photoshop COM 默认版本");
            comVersions=Select("Photoshop"); comVersions.DisplayMember="Key";comVersions.ValueMember="Value";comVersions.Width=260;
            Button("刷新",RefreshCom);
            Command("设为默认","photoshop.com.switch",()=>Idle && comVersions.SelectedItem!=null,()=>new {id=((KeyValuePair<string,string>)comVersions.SelectedItem).Value});
            Command("恢复原设置","photoshop.com.restore",()=>Idle);
            Page("updates","应用更新");
            Command("检查应用更新","application.update.check",()=>!UpdateInProgress());
            Command("下载并校验","application.update.download",()=>!UpdateInProgress() && Flag("application_update","available"));
            updateDownload=(Button)actions.Controls[1];
            Command("安装并重启后台","application.update.install",()=>!UpdateInProgress() && HasStagedUpdate() &&
                Flag("application_update","supported") && edited.Count==0 && Idle && !Flag("menu","visible") &&
                !Flag("photoshop","uxp_recovery","active"));
            updateInstall=(Button)actions.Controls[2];
            Toggle("自动检查更新","application.update.auto","application_update","auto_check");
            Page("diagnostics","诊断");
            diagnosticScope=Select("检测范围","综合检测（推荐）","菜单与快捷键","UXP安装与加载","运行与图层读取");
            Command("开始只读诊断","diagnostics.start",()=>!Flag("stability","active"),()=>new {scope=new[]{"all","menu","uxp","runtime"}[diagnosticScope.SelectedIndex]});
            Export("导出统一报告","diagnostics.export"); Export("导出自检报告","version.health.export");
            Command("标为已读","version.health.acknowledge");
            Page("stability","自动稳定性测试");
            testProfile=Select("测试强度","标准：3轮，24次新增图层","持续：10轮，80次新增图层");
            Command("开始测试","stability.start",()=>Idle && !Flag("stability","active"),()=>new {profile=testProfile.SelectedIndex==0?"standard":"extended"});
            Command("停止后续测试","stability.stop",()=>Flag("stability","active"));
            Command("清理测试文档","stability.cleanup",()=>Flag("stability","cleanup_available"));
            Export("导出测试报告","stability.export");
            Page("tasks","最近任务"); taskList=Select("任务"); taskList.Width=320;
            reports["tasks"].AccessibleName=T("任务详情");
            taskList.SelectedIndexChanged+=(sender,e)=>{if(!loading){PaintTask();UpdateButtons();}};
            Command("取消任务","tasks.cancel",CanCancelTask,()=>new {id=TaskId()});
            Command("核对 UXP 任务结果","tasks.reconcile",()=>Uxp);
            Export("导出任务诊断","tasks.list");
            taskRaw=new CheckBox { Text=T("原始记录"), AutoSize=true, Anchor=AnchorStyles.Left };
            taskRaw.CheckedChanged+=(sender,e)=>PaintTask();
            actions.Controls.Add(taskRaw);
            Page("logs","日志");Button("刷新日志",async()=>SetReport("logs",Convert.ToString(ControlClient.Get(await client.Call("logs.read"),"text"))));
            BuildNavigation(); ShowSection(selected);
        } finally {
            pages.ResumeLayout(true);
            ResumeLayout(true);
            if (redrawSuspended && !IsDisposed) {
                SendMessage(Handle, 0x000B, new IntPtr(1), IntPtr.Zero); // WM_SETREDRAW = TRUE
                Invalidate(true);
            }
            loading=false;
        }
    }
    TableLayoutPanel SettingsTable(string key,string caption)
    {
        var page=Page(key,caption);
        reports[key].Visible=false;
        var table=new TableLayoutPanel { Dock=DockStyle.Top, AutoSize=true, ColumnCount=2 };
        table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        table.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,100));
        var scroll=new Panel {Dock=DockStyle.Fill,AutoScroll=true};scroll.Controls.Add(table);page.Controls.Add(scroll);scroll.BringToFront();
        Button("保存",SaveSettings,()=>edited.Count>0);
        Button("取消",()=>{edited.Clear();PaintState();return Task.FromResult(0);},()=>edited.Count>0);
        return table;
    }
    void SettingsPage()
    {
        var keysTable=SettingsTable("settings","快捷键");
        var table=SettingsTable("behavior","菜单行为");
        Action<string,string,Control> field=(id,label,control)=>{
            int row=table.RowCount++; table.Controls.Add(new Label {AutoSize=true,Text=T(label),Anchor=AnchorStyles.Left},0,row);
            control.Dock=DockStyle.Fill;table.Controls.Add(control,1,row);settingsFields[id]=control;
            EventHandler change=(s,e)=>{if(!loading){edited.Add(id);UpdateButtons();}};
            if(control is CheckBox)((CheckBox)control).CheckedChanged+=change;
            else if(control is ComboBox)((ComboBox)control).SelectedIndexChanged+=change;
            else control.TextChanged+=change;
        };
        field("enabled","启用菜单与快捷键",new CheckBox());field("shortcut_corner_tip","按住组合功能键显示角落快捷键提示",new CheckBox());field("ime_hook","启用输入法钩子",new CheckBox());
        field("right_click_hide","在菜单内右键收起",new CheckBox());field("remote_compatibility","远程操作兼容",new CheckBox());
        field("open_control_on_start","启动时打开后台管理",new CheckBox());
        table=SettingsTable("advanced","高级设置");
        var renderer=new ComboBox {DropDownStyle=ComboBoxStyle.DropDownList};renderer.Items.AddRange(new[]{"cpu","auto","gpu"});field("render_mode","菜单渲染",renderer);
        field("gradient_layer_tint","渐变图层高亮颜色",new TextBox());field("update_url","更新清单 HTTPS 地址",new TextBox());
        field("menu_width","菜单宽度",new NumericUpDown {Minimum=300,Maximum=1200});
        field("menu_height","菜单高度",new NumericUpDown {Minimum=240,Maximum=1000});
        table=keysTable;
        var prefix=new ComboBox {DropDownStyle=ComboBoxStyle.DropDownList};
        prefix.Items.AddRange(new[]{"capslock","tab","`","space","xbutton1","xbutton2"}.Concat(Enumerable.Range(1,24).Select(n=>"f"+n)).ToArray());
        field("shortcut_prefix","组合功能键（保存时联动）",prefix);
        string[] keys={"toggle","hide","select","color","moveToTop","moveToBottom","selectAbove","selectBelow","extendAbove","extendBelow","copyShapeFill","copyStyle","pasteStyle","editStyle","convertSmartObject","cutMove","collapseGroups"};
        string[] labels={"按住唤出 / 松开执行","收起菜单","选择组内图层","橙色图层标签","移到顶部","移到底部","单选上一个图层","单选下一个图层","向上扩展多选","向下扩展多选","复制填充/文字样式","复制图层样式","粘贴样式 / 填充","打开图层样式","转换为智能对象","剪切移动图层","折叠 / 展开所在组"};
        for(int i=0;i<keys.Length;i++)field("shortcuts."+keys[i],labels[i],new TextBox());
    }
    void LoadFields()
    {
        loading=true;
        try { foreach(var field in settingsFields) {
            if(edited.Contains(field.Key))continue;
            var path=new[]{"settings"}.Concat(field.Key.Split('.')).ToArray(); object value=Value(path); var control=field.Value;
            if(control is CheckBox)((CheckBox)control).Checked=Equals(value,true);
            else if(control is NumericUpDown)((NumericUpDown)control).Value=Convert.ToDecimal(value);
            else if(control is ComboBox)((ComboBox)control).SelectedItem=Convert.ToString(value);
            else if(control.Text!=Convert.ToString(value))control.Text=Convert.ToString(value);
        }} finally {loading=false;}
    }
    async Task SaveSettings()
    {
        var current=await client.Status();
        var settings=(Map)ControlClient.Get(current,"settings");
        foreach(string id in edited) {
            var control=settingsFields[id];string[] path=id.Split('.');
            Map map=path.Length==1?settings:(Map)settings[path[0]];
            object value=control.Text;
            if(control is CheckBox)value=((CheckBox)control).Checked;
            if(control is NumericUpDown)value=(int)((NumericUpDown)control).Value;
            map[path.Last()]=value;
        }
        await client.Call("settings.save",new {settings});edited.Clear();
    }
    string SavePath(string filter,string suggested)
    {
        using(var dialog=new SaveFileDialog {Filter=filter,FileName=suggested})
            return dialog.ShowDialog(this)==DialogResult.OK?dialog.FileName:null;
    }
    void Export(string text,string action)
    {
        Button(text,async()=>{var value=await client.Call(action);string path=SavePath("JSON|*.json",action+".json");
            if(path!=null)File.WriteAllText(path,client.Json.Serialize(value),new UTF8Encoding(false));});
    }
    async Task RefreshCom()
    {
        var info=await client.Call("photoshop.com.status");comVersions.Items.Clear();
        foreach(Map v in Rows(info,"versions")){
            string id=Convert.ToString(ControlClient.Get(v,"id"));if(id!="")comVersions.Items.Add(new KeyValuePair<string,string>(
                Convert.ToString(ControlClient.Get(v,"name"))+" "+Convert.ToString(ControlClient.Get(v,"version")),id));
        }
        if(comVersions.Items.Count>0)comVersions.SelectedIndex=0;
        SetReport("com",Details(info));
    }
    async Task ImportPackage()
    {
        using(var dialog=new OpenFileDialog {Filter="ZIP|*.zip"}) {
            if(dialog.ShowDialog(this)!=DialogResult.OK)return;
            packageToken=null;packagePreview=null;string kind=Uxp?"uxp":"plugins";
            RememberPackage(kind,await client.Preview(kind,dialog.FileName));
        }
    }
    void RememberPackage(string kind,Map info)
    {
        packageToken=Convert.ToString(ControlClient.Get(info,"token"));packageKind=kind;
        notice.Text=T("待安装") + "  " + Convert.ToString(ControlClient.Get(info,"manifest","id"))+"  "+Convert.ToString(ControlClient.Get(info,"manifest","version"));
        if(String.IsNullOrEmpty(packageToken))throw new IOException(T("未取得包预览"));
        packagePreview=info;
    }
    async Task InstallPackage()
    {
        var token=packageToken;packageToken=null;packagePreview=null;
        await client.Call(packageKind=="uxp"?"uxp.install":"plugin.install",new {token,photoshop_exe=photoshopPath.Text});
    }
    static IEnumerable<Map> Rows(Map map,string key)
    {
        var list=ControlClient.Get(map,key) as IEnumerable;
        return list==null?Enumerable.Empty<Map>():list.Cast<object>().OfType<Map>();
    }
    static string Details(object value)
    {
        var output=new StringBuilder();
        Action<object,int> append=null;
        append=(item,level)=>{
            if(level>12 || output.Length>96000)return;
            var map=item as Map;var list=item as IList;
            if(map!=null)foreach(var pair in map){
                output.Append(' ',level*2).Append(pair.Key).Append("   ");
                if(pair.Value is Map || pair.Value is IList)output.AppendLine();
                append(pair.Value,level+1);
            }
            else if(list!=null)foreach(var member in list)append(member,level+1);
            else output.AppendLine(Convert.ToString(item));
        };
        append(value,0);return output.ToString();
    }
    void SetReport(string key,string text)
    {
        if(IsDisposed)return;
        var report=reports[key];if(report.Text!=text)report.Text=text;
    }
    Dictionary<string,object> Section(params string[] keys)
    {
        return keys.Where(state.ContainsKey).ToDictionary(key=>key,key=>state[key]);
    }
    string TaskId() { return taskList.SelectedItem==null?null:((KeyValuePair<string,string>)taskList.SelectedItem).Value; }
    bool CanCancelTask()
    {
        var tasks=Value("tasks") as Map;
        var id=TaskId();
        if(tasks==null || String.IsNullOrEmpty(id))return false;
        var row=Rows(tasks,"items").FirstOrDefault(item=>Equals(ControlClient.Get(item,"id"),id));
        if(row==null || Equals(ControlClient.Get(row,"restored"),true))return false;
        var phase=Convert.ToString(ControlClient.Get(row,"state"));
        return phase=="queued" || phase=="capturing" ||
               (phase=="running" && Equals(ControlClient.Get(row,"pre_dispatch"),true));
    }
    void TestTaskAndPackageState()
    {
        var row=new Map{{"id","qa1"},{"label","test"},{"state_label","test"}};
        state["tasks"]=new Map{{"items",new[]{row}}};
        foreach(var phase in new[]{"queued","capturing","cancel-requested","running","result-unknown","failed","succeeded"}){
            row["state"]=phase;PaintTask();
            if(CanCancelTask()!=(phase=="queued" || phase=="capturing"))throw new InvalidDataException("Invalid cancel state "+phase);
        }
        row["state"]="running";row["pre_dispatch"]=true;PaintTask();
        if(!CanCancelTask())throw new InvalidDataException("Cannot cancel at the dispatch barrier");
        row["pre_dispatch"]=false;PaintTask();
        if(CanCancelTask())throw new InvalidDataException("Can cancel after submission");
        row["pre_dispatch"]=true;row["restored"]=true;PaintTask();
        if(CanCancelTask())throw new InvalidDataException("Can cancel a restored dispatch");
        row["state"]="queued";row["restored"]=true;PaintTask();
        if(CanCancelTask())throw new InvalidDataException("Restored history became executable");
        TestTaskReport();
        state.Remove("tasks");
        state["photoshop"]=new Map{{"execution_backend","com-jsx"}};
        var entry=new Map{{"id","moveToTop"},{"label","test"},{"file","move.jsx"},{"capability","order.write"},
            {"parameters",new Map{{"to_top",true}}}};
        RememberPackage("plugins",new Map{{"manifest",new Map{{"id","test"},{"version","2.0.0"},
            {"backend",new Map{{"min","0.4.100"}}}}},{"commands",new[]{entry}},{"token","preview-token"}});
        var summary=PackageDetails();
        foreach(var key in new[]{"2.0.0","0.4.100","order.write","to_top = True","moveToTop"})
            if(!summary.Contains(key))throw new InvalidDataException("No script preview field "+key);
        packageToken=null;packagePreview=null;packageKind=null;
        state.Remove("photoshop");
    }
    string PackageDetails()
    {
        if(Uxp)return T("内置版本")+"   "+S("uxp","bundled_version")+Environment.NewLine+T("已安装版本")+"   "+S("uxp","version");
        var preview=packagePreview!=null && packageKind=="plugins" && packageToken!=null;
        var data=preview?packagePreview:Value("plugin") as Map;
        if(data==null)return "";
        string key=preview?"manifest":"active";
        var lines=new StringBuilder();
        lines.Append(T(preview?"待安装":"当前版本")).Append("   ").AppendLine(Convert.ToString(ControlClient.Get(data,key,"version")));
        foreach(var bound in new[]{"min","max"}){
            var version=Convert.ToString(ControlClient.Get(data,key,"backend",bound));
            if(!String.IsNullOrEmpty(version))lines.Append(T(bound=="min"?"最低后台版本":"最高后台版本")).Append("   ").AppendLine(version);
        }
        lines.AppendLine().AppendLine(T("脚本命令与参数"));
        foreach(var cmd in Rows(data,"commands")){
            lines.Append(T(Convert.ToString(ControlClient.Get(cmd,"label")))).Append("   ").AppendLine(Convert.ToString(ControlClient.Get(cmd,"id")));
            lines.Append("  ").Append(ControlClient.Get(cmd,"file")).Append("   ").Append(ControlClient.Get(cmd,"capability"));
            var parameters=ControlClient.Get(cmd,"parameters") as Map;
            if(parameters!=null)foreach(var arg in parameters)lines.Append("   ").Append(arg.Key).Append(" = ").Append(arg.Value);
            lines.AppendLine();
        }
        lines.AppendLine().AppendLine(T("仅在 Photoshop 已连接、文档已打开、焦点有效且无任务执行时运行。提交前可取消，提交后等待 Photoshop 返回结果。"));
        if(preview)lines.AppendLine(T("校验只能确认文件与清单一致。请只安装来源可信的脚本。"));
        return lines.ToString();
    }
    static string Field(Map row,string key) { return Convert.ToString(ControlClient.Get(row,key)); }

    void TestTaskReport()
    {
        var row=new Map{{"id","qa2"},{"label","move"},{"state","cancelled"},{"state_label","已取消"},
            {"restored",true},{"predecessor_id","qa1"},{"completed_step_count",3},
            {"predecessor_issue",new Map{{"label","style"},{"state_label","失败"},{"elapsed_ms",10},{"reason","different document"}}},
            {"completed_steps",new[]{new Map{{"label","color"},{"message","verified"},{"elapsed_ms",8}}}},
            {"timeline",new[]{new Map{{"state_label","排队中"},{"start_elapsed_ms",0},{"duration_ms",43},{"active",false}}}}};
        var tasks=new Map{{"items",new[]{row}},{"persistence_error","disk error"}};
        state["tasks"]=tasks;
        PaintTask();
        var report=reports["tasks"].Text;
        foreach(var expected in new[]{"disk error","different document","qa1","43 ms","verified","仅列出最近的步骤。","上次服务的历史记录"})
            if(!report.Contains(expected))throw new InvalidDataException("Missing task information: "+expected);
        taskRaw.Checked=true;
        if(!reports["tasks"].Text.Contains("predecessor_issue"))throw new InvalidDataException("Raw task missing");
        taskRaw.Checked=false;
        tasks["items"]=new[]{new Map{{"id","qa3"},{"label","new"}},row};
        PaintTask();
        if(TaskId()!="qa2")throw new InvalidDataException("Task selection changed on refresh");
        taskList.SelectedIndex=0;
        if(!reports["tasks"].Text.Contains("旧版本记录未采集阶段耗时。"))throw new InvalidDataException("Legacy task gained a timeline");
        state.Remove("tasks");
        PaintTask();
        if(TaskId()!=null || CanCancelTask() || !reports["tasks"].Text.Contains("尚无任务记录。"))
            throw new InvalidDataException("Empty task response left stale details");
    }

    string TaskReport(Map row)
    {
        if(row==null)return T("尚无任务记录。");
        if(taskRaw.Checked)return Details(row);
        var text=new StringBuilder();
        text.Append(T(Field(row,"label"))).Append("    ").Append(T(Field(row,"state_label")));
        if(row.ContainsKey("elapsed_ms"))text.Append("    ").Append(Field(row,"elapsed_ms")).Append(" ms");
        text.AppendLine();
        if(Equals(ControlClient.Get(row,"restored"),true))
            text.AppendLine(T("上次服务的历史记录 · 只读，不自动重跑"));
        if(Field(row,"state")=="queued" && row.ContainsKey("queue_timeout_seconds"))
            text.Append(T("等待前一项操作，最多")).Append(" ").Append(Field(row,"queue_timeout_seconds")).Append(" ").AppendLine(T("秒；执行前重新核验原文档与图层。"));
        var error=Field(row,"error");
        var message=Field(row,"message");
        if(error!="")text.AppendLine(T(error));
        if(message!="" && message!=error)text.AppendLine(T(message));
        var wait=Field(row,"wait_error");
        if(wait!="" && wait!=error)text.Append(T("曾停止等待：")).AppendLine(T(wait));

        var issue=ControlClient.Get(row,"predecessor_issue") as Map;
        if(issue!=null){
            text.Append(T("中止后续操作的步骤")).Append("    ").Append(T(Field(issue,"label")))
                .Append("    ").Append(T(Field(issue,"state_label"))).Append("    ").Append(Field(issue,"elapsed_ms")).AppendLine(" ms");
            if(Field(issue,"reason")!="")text.AppendLine(T(Field(issue,"reason")));
            text.Append(T("任务 ID：")).AppendLine(Field(row,"predecessor_id"));
        }
        var steps=Rows(row,"completed_steps").ToList();
        if(steps.Count>0){
            text.Append(T("已完成的前置步骤")).Append("    ").AppendLine(Field(row,"completed_step_count"));
            if(Field(row,"completed_step_count")!=steps.Count.ToString())text.AppendLine(T("仅列出最近的步骤。"));
            foreach(var step in steps){
                text.Append(T(Field(step,"label"))).Append("    ").Append(Field(step,"elapsed_ms")).Append(" ms    ")
                    .AppendLine(T(Field(step,"message")));
            }
        }
        var phases=Rows(row,"timeline").ToList();
        if(phases.Count==0)text.AppendLine(T("旧版本记录未采集阶段耗时。"));
        else {
            text.AppendLine().Append(T("阶段")).Append("\t\t").Append(T("开始于")).Append("\t").AppendLine(T("耗时"));
            foreach(var phase in phases){
                text.Append(T(Field(phase,"state_label"))).Append("\t\t").Append(Field(phase,"start_elapsed_ms"))
                    .Append(" ms\t").Append(Field(phase,"duration_ms")).Append(" ms");
                if(Equals(ControlClient.Get(phase,"active"),true))text.Append(T(" · 进行中"));
                text.AppendLine();
            }
        }
        var target=ControlClient.Get(row,"target") as Map;
        if(target!=null && target.ContainsKey("document_id")){
            text.Append(T("目标文档 ID：")).Append(Field(target,"document_id"));
            var layers=ControlClient.Get(target,"layer_ids") as IList;
            if(layers!=null)text.Append(" ").Append(T("· 选中")).Append(" ").Append(layers.Count).Append(" ").Append(T("个图层"));
            text.AppendLine();
        }
        text.Append(T("任务 ID：")).Append(Field(row,"id")).Append(" ").Append(T("· 通道：")).AppendLine(Field(row,"channel"));
        if(row.ContainsKey("created_at"))text.Append(T("开始时间：")).AppendLine(Field(row,"created_at"));
        return text.ToString();
    }
    void PaintTask()
    {
        var tasks=Value("tasks") as Map;
        var items=Rows(tasks,"items").ToList();
        var key=string.Join("|",items.Select(row=>Field(row,"id")+" "+Field(row,"state_label")+" "+Field(row,"label")));
        if(key!=taskKey){
            string previous=TaskId();loading=true;
            try {
                taskList.Items.Clear();taskList.DisplayMember="Key";taskList.ValueMember="Value";
                foreach(var row in items){
                    string id=Convert.ToString(ControlClient.Get(row,"id"));
                    taskList.Items.Add(new KeyValuePair<string,string>(T(Field(row,"label"))+"   "+T(Field(row,"state_label")),id));
                    if(id==previous)taskList.SelectedIndex=taskList.Items.Count-1;
                }
                if(taskList.SelectedIndex<0 && items.Count>0)taskList.SelectedIndex=0;
                taskKey=key;
            } finally {loading=false;}
        }
        var failure=Field(tasks,"persistence_error");
        var report=TaskReport(items.FirstOrDefault(row=>Equals(ControlClient.Get(row,"id"),TaskId())));
        SetReport("tasks",(failure==""?"":failure+Environment.NewLine)+report+Environment.NewLine+
            T("保留最近 64 次操作，并额外保留进行中和结果未知的任务。忙碌时新菜单操作会被拒绝。排队、读取目标和提交前核验时可取消。已提交的操作不会自动重试，迟到的结果按原任务更新。重启后历史记录只读。"));
    }
    void PaintState()
    {
        if(loading || !sections.ContainsKey(currentPage))return;
        ApplyPalette();
        string page=currentPage;
        switch(page){
        case "overview":
            RefreshOverview();break;
        case "settings":case "behavior":case "advanced":LoadFields();break;
        case "plugins":SetReport(page,T("UXP 执行插件")+"     v"+S("uxp","version")+"     "+T(Flag("uxp","enabled")?"已启用":"已暂停")+Environment.NewLine+S("uxp","plugin_dir")+Environment.NewLine+Environment.NewLine+T("诊断滤镜")+"     "+S("filter_install","message")+Environment.NewLine+T("画布背景组件")+"     "+S("canvas_install","message"));break;
        case "packages":SetReport(page,PackageDetails());break;
        case "updates":RefreshApplicationUpdate();break;
        case "diagnostics":SetReport(page,Details(Section("diagnostics","input_diagnostics","version_health")));break;
        case "stability":SetReport(page,T("使用临时文档测试菜单和图层操作。测试期间请勿操作 Photoshop。")+Environment.NewLine+Details(Value("stability")));break;
        case "tasks":PaintTask();break;
        }
        UpdateButtons();
    }
}
