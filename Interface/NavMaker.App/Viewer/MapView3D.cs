using System.Diagnostics;
using System.Numerics;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.OpenGL;
using Avalonia.OpenGL.Controls;
using Avalonia.Threading;
using NavMaker.App.Services;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Viewer;

/// <summary>3D view on raw OpenGL (ANGLE or desktop). The collision triangles live in one static VBO uploaded a few MB per
/// frame, layers are draw ranges, the slice is a clip test in the fragment shader, and a frame allocates nothing.</summary>
public sealed unsafe class MapView3D : OpenGlControlBase
{
    private ViewerViewModel? _vm;
    // Camera: orbit around _target, or free (fly) from _eye.
    private Vector3 _target, _eye; private float _dist = 1000, _yaw = -0.8f, _pitch = 0.6f, _speed;
    private Matrix4x4 _vp, _view, _proj;
    private Point _last, _down; private bool _drag, _moved; private PointerPointProperties _buttons;
    private readonly HashSet<Key> _keys = new();
    private readonly Stopwatch _clock = Stopwatch.StartNew(); private double _lastFrame;
    private float _sceneSize = 1000; private bool _fitPending;   // fit again once the surface really has a size

    // GL state
    private bool _ok; private uint _prog, _vao, _worldBuf, _triBuf, _lineBuf, _pointBuf;
    private int _uVp, _uSlice, _uMode, _uPoint;
    private World3D? _world; private int _uploaded; private AreaScene? _scene; private bool _worldDirty;
    private int _nTri, _nLine, _nPoint;
    private const int ChunkVerts = 262144;

    public MapView3D() { Focusable = true; }

    public void Attach(ViewerViewModel vm)
    {
        _vm = vm;
        vm.SceneChanged += () => RequestNextFrameRendering();
        vm.DataChanged += () => { _worldDirty = true; _fitPending = true; Fit(); };
        vm.FitRequested += Fit;
        if (vm.Data is not null) { _worldDirty = true; _fitPending = true; Fit(); }   // the tab is built lazily, after the data arrived
        vm.FocusRequested += (p, r) => { _target = new Vector3(p.X, p.Y, p.Z); _dist = Math.Max(r * 3, 120); if (vm.FlyMode) _eye = _target - Forward() * _dist; RequestNextFrameRendering(); };
    }

    public void Fit()
    {
        var d = _vm?.Data; if (d is null) return;
        _target = new Vector3((d.Mins.X + d.Maxs.X) / 2, (d.Mins.Y + d.Maxs.Y) / 2, (d.Mins.Z + d.Maxs.Z) / 2);
        _sceneSize = Math.Max(100, new Vector3(d.Maxs.X - d.Mins.X, d.Maxs.Y - d.Mins.Y, d.Maxs.Z - d.Mins.Z).Length());
        _dist = _sceneSize * 0.9f; _speed = _sceneSize * 0.25f; _eye = _target - Forward() * _dist;
        RequestNextFrameRendering();
    }

    private Vector3 Forward() => -new Vector3(MathF.Cos(_pitch) * MathF.Cos(_yaw), MathF.Cos(_pitch) * MathF.Sin(_yaw), MathF.Sin(_pitch));

    // ---- GL plumbing -------------------------------------------------------------------------------------------------
    private delegate void D_I(int a); private delegate void D_II(int a, int b); private delegate void D_UU(uint a, uint b);
    private delegate void D_GenN(int n, uint* ids); private delegate void D_Bind(int t, uint id); private delegate void D_BindVao(uint id);
    private delegate void D_BufData(int t, nint size, void* data, int usage); private delegate void D_BufSub(int t, nint off, nint size, void* data);
    private delegate uint D_Create(int t); private delegate uint D_Create0();
    private delegate void D_ShaderSrc(uint s, int n, nint* str, int* len); private delegate void D_Compile(uint s);
    private delegate void D_GetIv(uint s, int pname, int* v); private delegate void D_Log(uint s, int max, int* len, byte* buf);
    private delegate void D_Use(uint p); private delegate int D_Loc(uint p, byte* name);
    private delegate void D_UMat(int loc, int n, byte transpose, float* m); private delegate void D_U1f(int loc, float v); private delegate void D_U1i(int loc, int v);
    private delegate void D_VAP(uint idx, int size, int type, byte norm, int stride, nint ptr); private delegate void D_Enable(uint i);
    private delegate void D_Draw(int mode, int first, int count); private delegate void D_Viewport(int x, int y, int w, int h);
    private delegate void D_ClearColor(float r, float g, float b, float a); private delegate void D_Clear(int mask);
    private delegate void D_Offset(float a, float b); private delegate nint D_GetString(int name); private delegate void D_Bool(int cap);

    private D_GenN _genBuffers = null!, _genVaos = null!; private D_Bind _bindBuffer = null!; private D_BindVao _bindVao = null!;
    private D_BufData _bufferData = null!; private D_BufSub _bufferSub = null!; private D_Create _createShader = null!; private D_Create0 _createProgram = null!;
    private D_ShaderSrc _shaderSource = null!; private D_Compile _compile = null!; private D_GetIv _getShaderiv = null!, _getProgramiv = null!; private D_Log _shaderLog = null!, _programLog = null!;
    private D_UU _attach = null!; private D_Compile _link = null!; private D_Use _useProgram = null!; private D_Loc _uniformLoc = null!;
    private D_UMat _uniformMat = null!; private D_U1f _uniform1f = null!; private D_U1i _uniform1i = null!; private D_VAP _vertexAttrib = null!; private D_Enable _enableAttrib = null!;
    private D_Draw _drawArrays = null!; private D_Viewport _viewport = null!; private D_ClearColor _clearColor = null!; private D_Clear _clear = null!;
    private D_Offset _polygonOffset = null!; private D_GetString _getString = null!; private D_Bool _enable = null!, _disable = null!; private D_I _depthFunc = null!;
    private D_I _lineWidth = null!;

    private T Fn<T>(GlInterface gl, string name) where T : Delegate
    {
        nint p = gl.GetProcAddress(name);
        if (p == 0) throw new InvalidOperationException("OpenGL function missing: " + name);
        return Marshal.GetDelegateForFunctionPointer<T>(p);
    }

    protected override void OnOpenGlInit(GlInterface gl)
    {
        try
        {
            _genBuffers = Fn<D_GenN>(gl, "glGenBuffers"); _genVaos = Fn<D_GenN>(gl, "glGenVertexArrays"); _bindBuffer = Fn<D_Bind>(gl, "glBindBuffer"); _bindVao = Fn<D_BindVao>(gl, "glBindVertexArray");
            _bufferData = Fn<D_BufData>(gl, "glBufferData"); _bufferSub = Fn<D_BufSub>(gl, "glBufferSubData"); _createShader = Fn<D_Create>(gl, "glCreateShader"); _createProgram = Fn<D_Create0>(gl, "glCreateProgram");
            _shaderSource = Fn<D_ShaderSrc>(gl, "glShaderSource"); _compile = Fn<D_Compile>(gl, "glCompileShader"); _getShaderiv = Fn<D_GetIv>(gl, "glGetShaderiv"); _getProgramiv = Fn<D_GetIv>(gl, "glGetProgramiv");
            _shaderLog = Fn<D_Log>(gl, "glGetShaderInfoLog"); _programLog = Fn<D_Log>(gl, "glGetProgramInfoLog"); _attach = Fn<D_UU>(gl, "glAttachShader"); _link = Fn<D_Compile>(gl, "glLinkProgram");
            _useProgram = Fn<D_Use>(gl, "glUseProgram"); _uniformLoc = Fn<D_Loc>(gl, "glGetUniformLocation"); _uniformMat = Fn<D_UMat>(gl, "glUniformMatrix4fv"); _uniform1f = Fn<D_U1f>(gl, "glUniform1f");
            _uniform1i = Fn<D_U1i>(gl, "glUniform1i"); _vertexAttrib = Fn<D_VAP>(gl, "glVertexAttribPointer"); _enableAttrib = Fn<D_Enable>(gl, "glEnableVertexAttribArray"); _drawArrays = Fn<D_Draw>(gl, "glDrawArrays");
            _viewport = Fn<D_Viewport>(gl, "glViewport"); _clearColor = Fn<D_ClearColor>(gl, "glClearColor"); _clear = Fn<D_Clear>(gl, "glClear"); _polygonOffset = Fn<D_Offset>(gl, "glPolygonOffset");
            _getString = Fn<D_GetString>(gl, "glGetString"); _enable = Fn<D_Bool>(gl, "glEnable"); _disable = Fn<D_Bool>(gl, "glDisable"); _depthFunc = Fn<D_I>(gl, "glDepthFunc"); _lineWidth = Fn<D_I>(gl, "glLineWidth");

            string version = Marshal.PtrToStringAnsi(_getString(0x1F02)) ?? "";
            string head = version.Contains("OpenGL ES", StringComparison.OrdinalIgnoreCase) ? "#version 300 es\nprecision highp float;\nprecision highp int;\n" : "#version 330 core\n";
            _prog = Link(head + Vs, head + Fs);
            _uVp = Loc("uVP"); _uSlice = Loc("uSlice"); _uMode = Loc("uMode"); _uPoint = Loc("uPoint");
            uint id; _genVaos(1, &id); _vao = id;
            uint* b = stackalloc uint[4]; _genBuffers(4, b); _worldBuf = b[0]; _triBuf = b[1]; _lineBuf = b[2]; _pointBuf = b[3];
            _ok = true; Dispatcher.UIThread.Post(() => { if (_vm is not null) _vm.GlStatus = version; });
        }
        catch (Exception ex)
        {
            _ok = false; string m = ex.Message; Dispatcher.UIThread.Post(() => { if (_vm is not null) _vm.GlStatus = "3D unavailable: " + m; });
        }
    }

    private int Loc(string n) { var b = System.Text.Encoding.ASCII.GetBytes(n + "\0"); fixed (byte* p = b) return _uniformLoc(_prog, p); }

    private uint Link(string vs, string fs)
    {
        uint Compile(int type, string src)
        {
            uint s = _createShader(type); var bytes = System.Text.Encoding.UTF8.GetBytes(src);
            fixed (byte* p = bytes) { nint pp = (nint)p; int len = bytes.Length; _shaderSource(s, 1, &pp, &len); }
            _compile(s); int ok; _getShaderiv(s, 0x8B81, &ok);
            if (ok == 0) { var log = new byte[2048]; int n; fixed (byte* l = log) _shaderLog(s, log.Length, &n, l); throw new InvalidOperationException("shader: " + System.Text.Encoding.UTF8.GetString(log, 0, n)); }
            return s;
        }
        uint v = Compile(0x8B31, vs), f = Compile(0x8B30, fs), prog = _createProgram();
        _attach(prog, v); _attach(prog, f); _link(prog); int linked; _getProgramiv(prog, 0x8B82, &linked);
        if (linked == 0) { var log = new byte[2048]; int n; fixed (byte* l = log) _programLog(prog, log.Length, &n, l); throw new InvalidOperationException("link: " + System.Text.Encoding.UTF8.GetString(log, 0, n)); }
        return prog;
    }

    private const string Vs = """
        layout(location=0) in vec3 aP; layout(location=1) in vec4 aC;
        uniform mat4 uVP; uniform float uPoint;
        out vec4 vC; out vec3 vW;
        void main(){ vC=aC; vW=aP; gl_Position=uVP*vec4(aP,1.0); gl_PointSize=uPoint; }
        """;

    // uMode 0: flat, 1: lit by the screen-space normal (geometry), 2: point sprite whose shape is in alpha.
    private const string Fs = """
        in vec4 vC; in vec3 vW; uniform float uSlice; uniform int uMode; out vec4 o;
        void main(){
          if(vW.z>uSlice) discard;
          vec4 c=vec4(vC.rgb,1.0);
          if(uMode==1){ vec3 n=normalize(cross(dFdx(vW),dFdy(vW))); c.rgb*=0.55+0.45*abs(n.z); }
          if(uMode==2){
            vec2 p=gl_PointCoord*2.0-1.0; int s=int(vC.a*255.0+0.5);
            if(s==1&&length(p)>1.0) discard;
            if(s==3&&abs(p.x)>(p.y+1.0)*0.5) discard;
            if(s==4&&abs(p.x)+abs(p.y)>1.0) discard;
            if(s==5&&abs(abs(p.x)-abs(p.y))>0.3) discard;
          }
          o=c; }
        """;

    protected override void OnOpenGlDeinit(GlInterface gl) { _ok = false; }

    protected override void OnOpenGlRender(GlInterface gl, int fb)
    {
        var vm = _vm; if (!_ok || vm is null) return;
        double now = _clock.Elapsed.TotalSeconds; float dt = (float)Math.Min(0.1, now - _lastFrame); _lastFrame = now;
        bool moving = Move(dt);
        double scale = TopLevel.GetTopLevel(this)?.RenderScaling ?? 1;
        int w = Math.Max(1, (int)(Bounds.Width * scale)), h = Math.Max(1, (int)(Bounds.Height * scale));
        _viewport(0, 0, w, h); _clearColor(0.071f, 0.078f, 0.09f, 1); _clear(0x4100); _enable(0xB71); _depthFunc(0x203);

        if (_fitPending && w > 64 && h > 64) { _fitPending = false; Fit(); }
        var eye = vm.FlyMode ? _eye : _target - Forward() * _dist;
        float near = Math.Max(0.5f, _sceneSize * 0.0005f);
        _view = Matrix4x4.CreateLookAt(eye, eye + Forward(), Vector3.UnitZ);
        _proj = Matrix4x4.CreatePerspectiveFieldOfView(1.0f, (float)w / h, near, _sceneSize * 20);
        _vp = _view * _proj;

        SyncBuffers(vm);
        _useProgram(_prog); _bindVao(_vao);
        fixed (Matrix4x4* m = &_vp) _uniformMat(_uVp, 1, 0, (float*)m);
        float slice = vm.Options.SliceZ; _uniform1f(_uSlice, slice);

        if (_world is not null && _uploaded > 0)
        {
            Layout(_worldBuf); _uniform1i(_uMode, 1); _uniform1f(_uPoint, 1);
            for (int i = 0; i < 4; i++)
            {
                if (!vm.Options.Layers.HasFlag(World3D.RangeLayers[i])) continue;
                var (first, count) = _world.Ranges[i]; int n = Math.Min(count, _uploaded - first);
                if (n > 0) _drawArrays(4, first, n - n % 3);
            }
        }
        _uniform1i(_uMode, 0);
        _enable(0x8037); _polygonOffset(-2, -2);
        if (_nTri > 0) { Layout(_triBuf); _drawArrays(4, 0, _nTri); }
        _disable(0x8037);
        if (_nLine > 0) { Layout(_lineBuf); _drawArrays(1, 0, _nLine); }
        if (vm.SelectedArea is { } sel) DrawSelection(sel);
        if (_nPoint > 0) { Layout(_pointBuf); _uniform1i(_uMode, 2); _uniform1f(_uPoint, 9 * (float)scale); _enable(0x8642); _drawArrays(0, 0, _nPoint); _disable(0x8642); }

        if (moving || _uploaded < (_world?.Verts.Length ?? 0)) RequestNextFrameRendering();
    }

    private readonly Vertex[] _selVerts = new Vertex[8];
    private void DrawSelection(NavArea a)
    {
        var c = a.Corners; uint col = 0xFFFFFFFF;
        for (int k = 0; k < 4; k++) { int n = (k + 1) % 4; _selVerts[k * 2] = new(c[k * 3], c[k * 3 + 1], c[k * 3 + 2] + 4, col); _selVerts[k * 2 + 1] = new(c[n * 3], c[n * 3 + 1], c[n * 3 + 2] + 4, col); }
        _bindBuffer(0x8892, _selBuf());
        fixed (Vertex* p = _selVerts) _bufferData(0x8892, 8 * sizeof(Vertex), p, 0x88E8);
        Layout(_selBuf()); _drawArrays(1, 0, 8);
    }

    private uint _sel; private uint _selBuf() { if (_sel == 0) { uint id; _genBuffers(1, &id); _sel = id; } return _sel; }

    private void Layout(uint buf)
    {
        _bindBuffer(0x8892, buf);
        _enableAttrib(0); _enableAttrib(1);
        _vertexAttrib(0, 3, 0x1406, 0, 16, 0); _vertexAttrib(1, 4, 0x1401, 1, 16, 12);
    }

    private void SyncBuffers(ViewerViewModel vm)
    {
        if (_worldDirty || !ReferenceEquals(_world, vm.World))
        {
            _world = vm.World; _uploaded = 0; _worldDirty = false;
            _bindBuffer(0x8892, _worldBuf);
            _bufferData(0x8892, (nint)((_world?.Verts.Length ?? 0) * (long)sizeof(Vertex)), null, 0x88E4);
        }
        if (_world is not null && _uploaded < _world.Verts.Length)
        {
            int n = Math.Min(ChunkVerts, _world.Verts.Length - _uploaded);
            _bindBuffer(0x8892, _worldBuf);
            fixed (Vertex* p = &_world.Verts[_uploaded]) _bufferSub(0x8892, (nint)(_uploaded * (long)sizeof(Vertex)), (nint)(n * (long)sizeof(Vertex)), p);
            _uploaded += n;
        }
        if (!ReferenceEquals(_scene, vm.Scene))
        {
            _scene = vm.Scene;
            _nTri = Upload(_triBuf, _scene?.Tris); _nLine = Upload(_lineBuf, _scene?.Lines); _nPoint = Upload(_pointBuf, _scene?.Points);
        }
    }

    private int Upload(uint buf, Vertex[]? v)
    {
        if (v is null || v.Length == 0) return 0;
        _bindBuffer(0x8892, buf);
        fixed (Vertex* p = v) _bufferData(0x8892, (nint)(v.Length * (long)sizeof(Vertex)), p, 0x88E4);
        return v.Length;
    }

    // ---- camera ------------------------------------------------------------------------------------------------------
    private bool Move(float dt)
    {
        if (_keys.Count == 0 || _vm is null) return false;
        float s = (_speed <= 0 ? 200 : _speed) * dt * (_keys.Contains(Key.LeftShift) ? 3 : 1);
        var f = Forward(); var right = Vector3.Normalize(Vector3.Cross(f, Vector3.UnitZ)); Vector3 mv = default;
        if (_keys.Contains(Key.W) || _keys.Contains(Key.Up)) mv += f; if (_keys.Contains(Key.S) || _keys.Contains(Key.Down)) mv -= f;
        if (_keys.Contains(Key.D) || _keys.Contains(Key.Right)) mv += right; if (_keys.Contains(Key.A) || _keys.Contains(Key.Left)) mv -= right;
        if (_keys.Contains(Key.E)) mv += Vector3.UnitZ; if (_keys.Contains(Key.Q)) mv -= Vector3.UnitZ;
        if (mv == default) return false;
        if (_vm.FlyMode) _eye += mv * s; else _target += mv * s;
        return true;
    }

    protected override void OnKeyDown(KeyEventArgs e) { _keys.Add(e.Key); if (e.Key == Key.Home) Fit(); if (e.Key == Key.F && _vm is not null) _vm.FlyMode = !_vm.FlyMode; RequestNextFrameRendering(); }
    protected override void OnKeyUp(KeyEventArgs e) { _keys.Remove(e.Key); }
    protected override void OnLostFocus(Avalonia.Interactivity.RoutedEventArgs e) { _keys.Clear(); base.OnLostFocus(e); }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        Focus(); _last = _down = e.GetPosition(this); _drag = true; _moved = false; _buttons = e.GetCurrentPoint(this).Properties; e.Pointer.Capture(this);
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        if (!_drag || _vm is null) return;
        var p = e.GetPosition(this); float dx = (float)(p.X - _last.X), dy = (float)(p.Y - _last.Y); _last = p;
        if (!_moved && Math.Abs(p.X - _down.X) + Math.Abs(p.Y - _down.Y) < 4) return;
        _moved = true;
        if (_buttons.IsLeftButtonPressed)
        {
            if (_vm.FlyMode) { _yaw -= dx * 0.004f; _pitch = Math.Clamp(_pitch + dy * 0.004f * -1, -1.5f, 1.5f); }
            else { _yaw -= dx * 0.006f; _pitch = Math.Clamp(_pitch + dy * 0.006f, -1.5f, 1.5f); }
        }
        else
        {
            var right = Vector3.Normalize(Vector3.Cross(Forward(), Vector3.UnitZ)); var up = Vector3.Cross(right, Forward());
            float k = (_vm.FlyMode ? 1 : _dist) * 0.0016f;
            if (_vm.FlyMode) _eye += (-right * dx + up * dy) * k * 100; else _target += (-right * dx + up * dy) * k;
        }
        RequestNextFrameRendering();
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        _drag = false; e.Pointer.Capture(null);
        if (!_moved) Pick(e.GetPosition(this));
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        if (_vm?.FlyMode == true) _speed = Math.Clamp(_speed * MathF.Pow(1.2f, (float)e.Delta.Y), 5, _sceneSize * 5);
        else _dist = Math.Clamp(_dist * MathF.Pow(0.88f, (float)e.Delta.Y), 5, _sceneSize * 8);
        RequestNextFrameRendering();
    }

    /// <summary>Ray against the two triangles of every shown area; at most 2 x 20 thousand tests per click.</summary>
    private void Pick(Point p)
    {
        var vm = _vm; var sc = vm?.Scene; if (vm is null || sc is null || !vm.Options.Layers.HasFlag(Layer.Areas)) return;
        if (!Matrix4x4.Invert(_vp, out var inv)) return;
        float nx = (float)(p.X / Bounds.Width * 2 - 1), ny = (float)(1 - p.Y / Bounds.Height * 2);
        Vector3 Un(float z) { var v = Vector4.Transform(new Vector4(nx, ny, z, 1), inv); return new Vector3(v.X, v.Y, v.Z) / v.W; }
        var o = Un(-1); var dir = Vector3.Normalize(Un(1) - o);
        float best = float.MaxValue; NavArea? hit = null;
        foreach (var da in sc.Areas)
        {
            var c = da.Area.Corners;
            float t = Math.Min(Ray(o, dir, c, 0, 3, 6), Ray(o, dir, c, 0, 6, 9));
            if (t < best) { best = t; hit = da.Area; }
        }
        vm.Select(hit);
    }

    private static float Ray(Vector3 o, Vector3 d, float[] c, int a, int b, int e)
    {
        var p0 = new Vector3(c[a], c[a + 1], c[a + 2]); var p1 = new Vector3(c[b], c[b + 1], c[b + 2]); var p2 = new Vector3(c[e], c[e + 1], c[e + 2]);
        var e1 = p1 - p0; var e2 = p2 - p0; var h = Vector3.Cross(d, e2); float det = Vector3.Dot(e1, h);
        if (MathF.Abs(det) < 1e-9f) return float.MaxValue;
        float f = 1 / det; var s = o - p0; float u = f * Vector3.Dot(s, h); if (u < 0 || u > 1) return float.MaxValue;
        var q = Vector3.Cross(s, e1); float v = f * Vector3.Dot(d, q); if (v < 0 || u + v > 1) return float.MaxValue;
        float t = f * Vector3.Dot(e2, q); return t > 0 ? t : float.MaxValue;
    }
}
