//===========================================================
// 文件：ECGViewer.h
// 功能：ECG波形查看器 — 应用程序类、文档类、视图类、主框架类声明
//===========================================================
#pragma once
#include "resource.h"

// ========== 应用程序类 ==========
class CECGApp : public CWinApp
{
public:
    ULONG_PTR m_gdiplusToken;
    virtual BOOL InitInstance();
    virtual int  ExitInstance();
    DECLARE_MESSAGE_MAP()
};

// ========== ECG数据点结构 ==========
struct ECGPoint { float time; float value; };

// ========== 文档类 ==========
class CECGDoc : public CDocument
{
protected:
    DECLARE_DYNCREATE(CECGDoc)
public:
    std::vector<ECGPoint> m_data;   // ECG数据
    float m_zoomX = 1.0f;               // X轴缩放
    float m_zoomY = 1.0f;               // Y轴缩放
    float m_offsetX = 0.0f;             // X偏移（滚动）
    CString m_fileName;

    void LoadDefaultData();         // 加载内置示例数据
    BOOL LoadFile(LPCTSTR path);    // 从文件加载
    float GetMaxValue() const;
    float GetMaxTime() const;

protected:
    virtual BOOL OnNewDocument();
    DECLARE_MESSAGE_MAP()
};

// ========== 视图类（GDI+绘制） ==========
class CECGView : public CScrollView
{
protected:
    DECLARE_DYNCREATE(CECGView)
public:
    CECGDoc* GetDocument() const;
    virtual void OnDraw(CDC* pDC);
    virtual void OnInitialUpdate();

    afx_msg BOOL OnMouseWheel(UINT nFlags, short zDelta, CPoint pt);
    afx_msg void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
    afx_msg void OnEcgLoad();
    afx_msg void OnEcgZoomIn();
    afx_msg void OnEcgZoomOut();
    afx_msg void OnEcgReset();

    DECLARE_MESSAGE_MAP()
};

// ========== 主框架类 ==========
class CMainFrame : public CFrameWnd
{
protected:
    DECLARE_DYNCREATE(CMainFrame)
    CStatusBar m_wndStatusBar;
    afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
    afx_msg void OnViewToolBar() { ShowControlBar(&m_wndToolBar, !m_wndToolBar.IsVisible(), FALSE); }
    afx_msg void OnViewStatusBar() { ShowControlBar(&m_wndStatusBar, !m_wndStatusBar.IsVisible(), FALSE); }
    CToolBar m_wndToolBar;
    DECLARE_MESSAGE_MAP()
};
