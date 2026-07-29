//===========================================================
// 文件：ECGViewer.cpp
// 功能：ECG波形查看器完整实现
//       MFC SDI + GDI+ 渲染 + 缩放/滚动 + 文件加载
//===========================================================
#include "stdafx.h"
#include "ECGViewer.h"
using namespace Gdiplus;

// ==================== 应用程序类 ====================
BEGIN_MESSAGE_MAP(CECGApp, CWinApp)
    ON_COMMAND(ID_FILE_NEW,  CWinApp::OnFileNew)
    ON_COMMAND(ID_FILE_OPEN, CWinApp::OnFileOpen)
END_MESSAGE_MAP()

CECGApp theApp;

BOOL CECGApp::InitInstance()
{
    // GDI+ 初始化
    GdiplusStartupInput gsi;
    GdiplusStartup(&m_gdiplusToken, &gsi, nullptr);

    InitCommonControls();
    CWinApp::InitInstance();

    CSingleDocTemplate* pDocTemplate = new CSingleDocTemplate(
        IDR_MAINFRAME,
        RUNTIME_CLASS(CECGDoc),
        RUNTIME_CLASS(CMainFrame),
        RUNTIME_CLASS(CECGView));
    AddDocTemplate(pDocTemplate);

    CCommandLineInfo cmdInfo;
    ParseCommandLine(cmdInfo);
    if (!ProcessShellCommand(cmdInfo)) return FALSE;

    m_pMainWnd->ShowWindow(SW_SHOWMAXIMIZED);
    m_pMainWnd->UpdateWindow();
    return TRUE;
}

int CECGApp::ExitInstance()
{
    GdiplusShutdown(m_gdiplusToken);
    return CWinApp::ExitInstance();
}

// ==================== 内置示例ECG数据 ====================
// 模拟一个正常窦性心律波形（P-QRS-T）
static float g_defaultECG[] = {
    0,0, 0,0.02,0.01,0.03,0.02,0.04,0.03,0.05,0.04,0.06,0.05,0.07,  // 基线
    0.06,0.09,0.07,0.13,0.08,0.20,0.09,0.15,0.10,0.09,0.11,0.05,     // P波
    0.12,0.03,0.13,0.02,0.14,0.01,0.15,0.01,0.16,0.01,               // PR段
    0.17,-0.02,0.18,-0.05,0.19,-0.03,0.20,0.0,0.21,0.8,0.22,2.5,    // QRS波
    0.23,1.5,0.24,0.3,0.25,0.08,0.26,0.02,0.27,0.01,                 // ST段
    0.28,0.05,0.29,0.12,0.30,0.09,0.31,0.04,0.32,0.01,               // T波
    0.33,0.0,0.34,0.0,0.35,0.0,                                       // 基线
    // 第二周期
    0.36,0,0.37,0.03,0.38,0.04,0.39,0.05,0.40,0.06,
    0.41,0.08,0.42,0.15,0.43,0.18,0.44,0.12,0.45,0.06,0.46,0.03,
    0.47,0.02,0.48,0.01,0.49,0.01,0.50,0.01,0.51,0.01,
    0.52,-0.01,0.53,-0.04,0.54,-0.02,0.55,0.0,0.56,0.7,0.57,2.3,
    0.58,1.4,0.59,0.25,0.60,0.07,0.61,0.02,0.62,0.01,
    0.63,0.04,0.64,0.10,0.65,0.08,0.66,0.03,0.67,0.01,
    0.68,0.0,0.69,0.0,0.70,0.0,
    // 第三周期
    0.71,0,0.72,0.03,0.73,0.05,0.74,0.06,0.75,0.07,
    0.76,0.09,0.77,0.16,0.78,0.19,0.79,0.13,0.80,0.07,0.81,0.04,
    0.82,0.02,0.83,0.01,0.84,0.01,0.85,0.01,0.86,0.01,
    0.87,-0.02,0.88,-0.05,0.89,-0.03,0.90,0.0,0.91,0.75,0.92,2.4,
    0.93,1.5,0.94,0.28,0.95,0.07,0.96,0.02,0.97,0.01,
    0.98,0.05,0.99,0.11,1.00,0.08,1.01,0.03,1.02,0.01,
    1.03,0.0,1.04,0.0,1.05,0.0
};
static int g_defaultCount = sizeof(g_defaultECG) / sizeof(float) / 2;

// ==================== 文档类 ====================
IMPLEMENT_DYNCREATE(CECGDoc, CDocument)
BEGIN_MESSAGE_MAP(CECGDoc, CDocument)
END_MESSAGE_MAP()

BOOL CECGDoc::OnNewDocument()
{
    if (!CDocument::OnNewDocument()) return FALSE;
    LoadDefaultData();
    return TRUE;
}

void CECGDoc::LoadDefaultData()
{
    m_data.clear();
    for (int i = 0; i < g_defaultCount; i++)
        m_data.push_back({ g_defaultECG[i*2], g_defaultECG[i*2+1] });
    m_fileName = _T("示例ECG数据（内置）");
    m_zoomX = 1.0f; m_zoomY = 1.0f; m_offsetX = 0.0f;
}

BOOL CECGDoc::LoadFile(LPCTSTR path)
{
    // 简单CSV格式：time,value 每行一个点
    CStdioFile file;
    if (!file.Open(path, CFile::modeRead | CFile::typeText))
        return FALSE;

    m_data.clear();
    CString line;
    while (file.ReadString(line))
    {
        int pos = line.Find(_T(','));
        if (pos < 0) continue;
        float t = (float)_tstof(line.Left(pos));
        float v = (float)_tstof(line.Mid(pos + 1));
        m_data.push_back({ t, v });
    }
    file.Close();
    m_fileName = PathFindFileName(path);
    m_zoomX = 1.0f; m_zoomY = 1.0f; m_offsetX = 0.0f;
    return !m_data.empty();
}

float CECGDoc::GetMaxValue() const
{
    float m = 0;
    for (auto& p : m_data) if (fabsf(p.value) > m) m = fabsf(p.value);
    return (m > 0) ? m : 3.0f;
}

float CECGDoc::GetMaxTime() const
{
    return m_data.empty() ? 1.0f : m_data.back().time;
}

// ==================== 视图类 ====================
IMPLEMENT_DYNCREATE(CECGView, CScrollView)
BEGIN_MESSAGE_MAP(CECGView, CScrollView)
    ON_WM_MOUSEWHEEL()
    ON_WM_KEYDOWN()
    ON_COMMAND(ID_ECG_LOAD,    OnEcgLoad)
    ON_COMMAND(ID_ECG_ZOOMIN,  OnEcgZoomIn)
    ON_COMMAND(ID_ECG_ZOOMOUT, OnEcgZoomOut)
    ON_COMMAND(ID_ECG_RESET,   OnEcgReset)
END_MESSAGE_MAP()

CECGDoc* CECGView::GetDocument() const
{
    return static_cast<CECGDoc*>(m_pDocument);
}

void CECGView::OnInitialUpdate()
{
    CScrollView::OnInitialUpdate();
    CECGDoc* pDoc = GetDocument();
    if (pDoc) {
        SetScrollSizes(MM_TEXT, CSize(
            (int)(pDoc->GetMaxTime() * 400 * pDoc->m_zoomX + 200),
            1200));
    }
}

void CECGView::OnDraw(CDC* pDC)
{
    CECGDoc* pDoc = GetDocument();
    if (!pDoc || pDoc->m_data.size() < 2) return;

    CRect rc;
    GetClientRect(&rc);
    int w = rc.Width(), h = rc.Height();
    if (w <= 0 || h <= 0) return;

    // 双缓冲
    Bitmap bmp(w, h, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);

    // 深色背景
    SolidBrush bg(Color(15, 15, 25));
    g.FillRectangle(&bg, 0, 0, w, h);

    // ECG网格
    Pen gridPen(Color(30, 50, 80, 100));
    for (int i = 0; i < 20; i++) {
        REAL y = (REAL)(h * i / 20.0f);
        g.DrawLine(&gridPen, 0.0f, y, (REAL)w, y);
    }
    for (int i = 0; i < 30; i++) {
        REAL x = (REAL)(w * i / 30.0f);
        g.DrawLine(&gridPen, x, 0.0f, x, (REAL)h);
    }

    // 坐标参数
    float maxTime = pDoc->GetMaxTime();
    float maxVal = pDoc->GetMaxValue();
    float zx = pDoc->m_zoomX;
    float zy = pDoc->m_zoomY;
    float ox = pDoc->m_offsetX;

    float marginX = 40.0f, marginY = 20.0f;
    float plotW = w - marginX * 2, plotH = h - marginY * 2;

    // Y轴标签
    Font font(L"Consolas", 9);
    SolidBrush textBr(Color(150, 200, 200, 200));
    for (int i = 0; i <= 5; i++) {
        CStringW label;
        float val = maxVal * zy * (1.0f - i * 2.0f / 5.0f);
        label.Format(L"%.1f", val);
        PointF pt(2, marginY + plotH * i / 5.0f - 6);
        g.DrawString(label, -1, &font, pt, &textBr);
    }

    // 画波形
    Pen wavePen(Color(0, 220, 100), 1.8f);
    SolidBrush dotBrush(Color(255, 80, 80));

    FLOAT prevPX = -1, prevPY = -1;
    for (size_t i = 0; i < pDoc->m_data.size(); i++)
    {
        float t = pDoc->m_data[i].time;
        float v = pDoc->m_data[i].value;

        float px = marginX + (t / maxTime) * plotW * zx - ox;
        float py = marginY + plotH / 2.0f - (v / (maxVal * 2.0f)) * plotH * zy;

        if (prevPX >= 0)
            g.DrawLine(&wavePen, prevPX, prevPY, px, py);

        g.FillEllipse(&dotBrush, px - 2.0f, py - 2.0f, 4.0f, 4.0f);

        prevPX = px; prevPY = py;
    }

    // 标题
    Font titleFont(L"Microsoft YaHei", 14, FontStyleBold);
    SolidBrush titleBr(Color(200, 220, 240, 255));
    CStringW title(pDoc->m_fileName);
    g.DrawString(title, -1, &titleFont, PointF(10, 5), &titleBr);

    // 图例
    Font legendFont(L"Microsoft YaHei", 9);
    SolidBrush legendBr(Color(150, 200, 255, 200));
    CStringW legend;
    legend.Format(L"点数: %d | 缩放X: %.1f | 缩放Y: %.1f | 滚轮缩放 | R键重置",
        (int)pDoc->m_data.size(), zx, zy);
    g.DrawString(legend, -1, &legendFont, PointF(10, (float)h - 22), &legendBr);

    // 输出到屏幕
    Graphics screen(pDC->GetSafeHdc());
    screen.DrawImage(&bmp, 0, 0, w, h);
}

// 滚轮缩放
BOOL CECGView::OnMouseWheel(UINT nFlags, short zDelta, CPoint pt)
{
    CECGDoc* pDoc = GetDocument();
    if (!pDoc) return FALSE;

    float factor = (zDelta > 0) ? 1.2f : 1.0f / 1.2f;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000)
        pDoc->m_zoomX = max(0.2f, min(20.0f, pDoc->m_zoomX * factor));
    else
        pDoc->m_zoomY = max(0.2f, min(20.0f, pDoc->m_zoomY * factor));

    Invalidate();
    return TRUE;
}

// 键盘
void CECGView::OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags)
{
    CECGDoc* pDoc = GetDocument();
    if (!pDoc) return;
    switch (nChar) {
    case 'R': case 'r': pDoc->m_zoomX = 1; pDoc->m_zoomY = 1; pDoc->m_offsetX = 0; Invalidate(); break;
    case VK_LEFT:  pDoc->m_offsetX -= 30; Invalidate(); break;
    case VK_RIGHT: pDoc->m_offsetX += 30; Invalidate(); break;
    case VK_UP:    pDoc->m_zoomY *= 1.2f; Invalidate(); break;
    case VK_DOWN:  pDoc->m_zoomY /= 1.2f; Invalidate(); break;
    }
    CScrollView::OnKeyDown(nChar, nRepCnt, nFlags);
}

void CECGView::OnEcgLoad()
{
    CFileDialog dlg(TRUE, _T("csv"), nullptr,
        OFN_FILEMUSTEXIST, _T("CSV文件(*.csv)|*.csv|文本文件(*.txt)|*.txt|所有文件|*.*||"));
    if (dlg.DoModal() == IDOK) {
        CECGDoc* pDoc = GetDocument();
        if (pDoc && pDoc->LoadFile(dlg.GetPathName()))
            Invalidate();
    }
}
void CECGView::OnEcgZoomIn()  { CECGDoc* p = GetDocument(); if(p){p->m_zoomX*=1.3f;p->m_zoomY*=1.3f;Invalidate();} }
void CECGView::OnEcgZoomOut() { CECGDoc* p = GetDocument(); if(p){p->m_zoomX/=1.3f;p->m_zoomY/=1.3f;Invalidate();} }
void CECGView::OnEcgReset()   { CECGDoc* p = GetDocument(); if(p){p->m_zoomX=1;p->m_zoomY=1;p->m_offsetX=0;Invalidate();} }

// ==================== 主框架类 ====================
IMPLEMENT_DYNCREATE(CMainFrame, CFrameWnd)
BEGIN_MESSAGE_MAP(CMainFrame, CFrameWnd)
    ON_WM_CREATE()
    ON_COMMAND(ID_VIEW_TOOLBAR,  OnViewToolBar)
    ON_COMMAND(ID_VIEW_STATUS_BAR, OnViewStatusBar)
END_MESSAGE_MAP()

int CMainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
    if (CFrameWnd::OnCreate(lpCreateStruct) == -1) return -1;

    // 状态栏
    m_wndStatusBar.Create(this);
    UINT indicators[] = { ID_SEPARATOR, ID_INDICATOR_CAPS, ID_INDICATOR_NUM };
    m_wndStatusBar.SetIndicators(indicators, 3);
    m_wndStatusBar.SetPaneInfo(0, ID_SEPARATOR, SBPS_STRETCH, 0);

    // 工具栏（简单文字按钮）
    if (m_wndToolBar.CreateEx(this, TBSTYLE_FLAT, WS_CHILD | WS_VISIBLE | CBRS_TOP | CBRS_TOOLTIPS))
    {
        m_wndToolBar.EnableDocking(CBRS_ALIGN_ANY);
        EnableDocking(CBRS_ALIGN_ANY);
        DockControlBar(&m_wndToolBar);
    }

    return 0;
}
