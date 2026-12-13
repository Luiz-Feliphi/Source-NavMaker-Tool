using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using NavMaker.App.Services;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Viewer;

/// <summary>Top view. The geometry is a pre-rendered raster (see TopDownRaster); areas, links and markers are vector batches
/// built once per change, so a pan or zoom only replays a handful of geometries.</summary>
public sealed class MapView2D : Control
{
    private ViewerViewModel? _vm;
    private double _cx, _cy, _zoom = 1;
    private WriteableBitmap? _bitmap; private Raster? _bitmapFor;
    private (IBrush brush, StreamGeometry geo)[] _fill = [];
    private (Pen pen, StreamGeometry geo)[] _lines = [];
    private AreaScene? _built;
    private Point _down; private bool _dragging, _moved;
    private static readonly IBrush Back = new SolidColorBrush(Color.FromRgb(0x12, 0x14, 0x17));

    public MapView2D() { Focusable = true; ClipToBounds = true; Cursor = new Cursor(StandardCursorType.Cross); }

    public void Attach(ViewerViewModel vm)
    {
        _vm = vm;
        vm.SceneChanged += () => InvalidateVisual();
        vm.FitRequested += Fit;
        vm.FocusRequested += (p, r) => { _cx = p.X; _cy = p.Y; _zoom = Math.Max(_zoom, Math.Max(1, Bounds.Height) / Math.Max(r * 4, 1)); InvalidateVisual(); };
        vm.DataChanged += Fit;
    }

    public void Fit()
    {
        var d = _vm?.Data; if (d is null || Bounds.Width < 1) return;
        _cx = (d.Mins.X + d.Maxs.X) / 2; _cy = (d.Mins.Y + d.Maxs.Y) / 2;
        _zoom = Math.Min(Bounds.Width / Math.Max(1, d.Maxs.X - d.Mins.X), Bounds.Height / Math.Max(1, d.Maxs.Y - d.Mins.Y)) * 0.95;
        InvalidateVisual();
    }

    protected override void OnSizeChanged(SizeChangedEventArgs e) { base.OnSizeChanged(e); if (e.PreviousSize.Width < 1) Fit(); }

    private Point ToScreen(double x, double y) => new((x - _cx) * _zoom + Bounds.Width / 2, -(y - _cy) * _zoom + Bounds.Height / 2);
    private (double x, double y) ToWorld(Point p) => ((p.X - Bounds.Width / 2) / _zoom + _cx, -(p.Y - Bounds.Height / 2) / _zoom + _cy);

    public override void Render(DrawingContext ctx)
    {
        ctx.FillRectangle(Back, new Rect(Bounds.Size));
        var vm = _vm; var d = vm?.Data;
        if (vm is null || d is null) return;
        if (vm.Raster is { } r)
        {
            if (!ReferenceEquals(_bitmapFor, r)) { _bitmap = ToBitmap(r); _bitmapFor = r; }
            if (_bitmap is not null)
            {
                var tl = ToScreen(r.MinX, r.MaxY); double s = _zoom / r.Scale;
                ctx.DrawImage(_bitmap, new Rect(0, 0, r.Width, r.Height), new Rect(tl.X, tl.Y, r.Width * s, r.Height * s));
            }
        }
        if (vm.Scene is { } sc)
        {
            if (!ReferenceEquals(_built, sc)) Build(sc);
            var m = Matrix.CreateScale(_zoom, -_zoom) * Matrix.CreateTranslation(Bounds.Width / 2 - _cx * _zoom, Bounds.Height / 2 + _cy * _zoom);
            using (ctx.PushTransform(m))
            {
                var edge = new Pen(new SolidColorBrush(Color.FromArgb(150, 10, 12, 14)), 1 / _zoom);
                foreach (var (b, g) in _fill) ctx.DrawGeometry(b, edge, g);
                foreach (var (p, g) in _lines) { p.Thickness = 1.3 / _zoom; ctx.DrawGeometry(null, p, g); }
                if (vm.SelectedArea is { } a)
                {
                    var c = a.Corners; var g = new StreamGeometry();
                    using (var gc = g.Open()) { gc.BeginFigure(new Point(c[0], c[1]), false); for (int k = 1; k < 4; k++) gc.LineTo(new Point(c[k * 3], c[k * 3 + 1])); gc.EndFigure(true); }
                    ctx.DrawGeometry(null, new Pen(Brushes.White, 3 / _zoom), g);
                }
            }
            foreach (var mk in sc.Markers) DrawMarker(ctx, ToScreen(mk.x, mk.y), mk.color, mk.shape);
        }
        DrawScale(ctx);
    }

    private static void DrawMarker(DrawingContext ctx, Point p, uint argb, Shape shape)
    {
        var brush = new SolidColorBrush(Color.FromUInt32(argb)); var pen = new Pen(Brushes.Black, 1);
        const double s = 5;
        switch (shape)
        {
            case Shape.Circle: ctx.DrawEllipse(brush, pen, p, s, s); break;
            case Shape.Square: ctx.DrawRectangle(brush, pen, new Rect(p.X - s, p.Y - s, 2 * s, 2 * s)); break;
            case Shape.Triangle: Poly(ctx, brush, pen, new Point(p.X, p.Y - s - 1), new Point(p.X + s + 1, p.Y + s), new Point(p.X - s - 1, p.Y + s)); break;
            case Shape.Diamond: Poly(ctx, brush, pen, new Point(p.X, p.Y - s - 1), new Point(p.X + s + 1, p.Y), new Point(p.X, p.Y + s + 1), new Point(p.X - s - 1, p.Y)); break;
            default:
                var cp = new Pen(brush, 2.5);
                ctx.DrawLine(cp, new Point(p.X - s, p.Y - s), new Point(p.X + s, p.Y + s)); ctx.DrawLine(cp, new Point(p.X - s, p.Y + s), new Point(p.X + s, p.Y - s)); break;
        }
    }

    private static void Poly(DrawingContext ctx, IBrush b, IPen p, params Point[] pts)
    {
        var g = new StreamGeometry();
        using (var gc = g.Open()) { gc.BeginFigure(pts[0], true); for (int i = 1; i < pts.Length; i++) gc.LineTo(pts[i]); gc.EndFigure(true); }
        ctx.DrawGeometry(b, p, g);
    }

    private void DrawScale(DrawingContext ctx)
    {
        double units = Math.Pow(10, Math.Floor(Math.Log10(120 / _zoom))); if (units * _zoom < 40) units *= 5; if (units * _zoom < 40) units *= 2;
        double len = units * _zoom, x = 14, y = Bounds.Height - 16;
        var pen = new Pen(Brushes.White, 2);
        ctx.DrawLine(pen, new Point(x, y), new Point(x + len, y));
        var ft = new FormattedText($"{units:0.###} u", System.Globalization.CultureInfo.InvariantCulture, FlowDirection.LeftToRight, Typeface.Default, 11, Brushes.White);
        ctx.DrawText(ft, new Point(x, y - 16));
    }

    private void Build(AreaScene sc)
    {
        _fill = sc.Fill2D.Select(b => ((IBrush)new SolidColorBrush(Color.FromUInt32(b.Color), 0.82), Poly(b.Xy, 4, true))).ToArray();
        _lines = sc.Lines2D.Select(b => (new Pen(new SolidColorBrush(Color.FromUInt32(b.Color)), 1), Poly(b.Xy, 2, false))).ToArray();
        _built = sc;
    }

    /// <summary>perVertex 4: quads (x,y per corner); 2: segments (two points).</summary>
    private static StreamGeometry Poly(float[] xy, int perVertex, bool closed)
    {
        var g = new StreamGeometry();
        using var gc = g.Open();
        int n = perVertex * 2;
        for (int i = 0; i + n <= xy.Length; i += n)
        {
            gc.BeginFigure(new Point(xy[i], xy[i + 1]), closed);
            for (int k = 1; k < perVertex; k++) gc.LineTo(new Point(xy[i + k * 2], xy[i + k * 2 + 1]));
            gc.EndFigure(closed);
        }
        return g;
    }

    private static WriteableBitmap? ToBitmap(Raster r)
    {
        var bmp = new WriteableBitmap(new PixelSize(r.Width, r.Height), new Vector(96, 96), PixelFormat.Bgra8888, AlphaFormat.Opaque);
        using var fb = bmp.Lock();
        // Opaque bitmap: the unpainted pixels take the backdrop colour so the picture needs no blending.
        var row = new byte[r.Width * 4];
        for (int y = 0; y < r.Height; y++)
        {
            Buffer.BlockCopy(r.Bgra, y * r.Width * 4, row, 0, row.Length);
            for (int x = 0; x < r.Width; x++) if (row[x * 4 + 3] == 0) { row[x * 4] = 0x17; row[x * 4 + 1] = 0x14; row[x * 4 + 2] = 0x12; row[x * 4 + 3] = 255; }
            System.Runtime.InteropServices.Marshal.Copy(row, 0, fb.Address + y * fb.RowBytes, row.Length);
        }
        return bmp;
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        Focus(); _down = e.GetPosition(this); _dragging = true; _moved = false; e.Pointer.Capture(this);
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        var p = e.GetPosition(this);
        var (wx, wy) = ToWorld(p); if (_vm is not null) _vm.Cursor = $"x {wx:0}  y {wy:0}";
        if (!_dragging) return;
        var dx = p.X - _down.X; var dy = p.Y - _down.Y;
        if (!_moved && Math.Abs(dx) + Math.Abs(dy) < 4) return;
        _moved = true; _cx -= dx / _zoom; _cy += dy / _zoom; _down = p; InvalidateVisual();
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        _dragging = false; e.Pointer.Capture(null);
        if (!_moved && _vm is not null) { var (wx, wy) = ToWorld(e.GetPosition(this)); _vm.SelectAt(wx, wy); }
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        var p = e.GetPosition(this); var (wx, wy) = ToWorld(p);
        _zoom = Math.Clamp(_zoom * Math.Pow(1.15, e.Delta.Y), 0.005, 200);
        _cx = wx - (p.X - Bounds.Width / 2) / _zoom; _cy = wy + (p.Y - Bounds.Height / 2) / _zoom; InvalidateVisual();
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        double step = 60 / _zoom;
        switch (e.Key)
        {
            case Key.Left: _cx -= step; break; case Key.Right: _cx += step; break;
            case Key.Up: _cy += step; break; case Key.Down: _cy -= step; break;
            case Key.OemPlus or Key.Add: _zoom *= 1.2; break; case Key.OemMinus or Key.Subtract: _zoom /= 1.2; break;
            case Key.Home: Fit(); break; default: return;
        }
        e.Handled = true; InvalidateVisual();
    }
}
