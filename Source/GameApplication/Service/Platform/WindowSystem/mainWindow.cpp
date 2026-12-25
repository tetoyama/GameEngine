// =======================================================================
// 
// mainWindow.cpp
// 
// =======================================================================
#include "buildSetting.h"
#include "mainWindow.h"
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#include "Backends/ImGui/imgui_impl_win32.h"

#include "windowSystem.h"

#include "DebugTools/ImGuiSystem.h"
#include "DebugTools/DebugSystem.h"
#include "Graphics/mainRenderer.h"
#include "Platform/InputSystem/InputSystem.h"
#include <Icon/icon.h>
#include "Config/appConfig.h"
#include "Project/ProjectPaths.h"

#define MAINWINDOW_LOG(level, msg) do { if(m_debugLog) { m_debugLog->Log(level, msg, __FUNCTION__, __FILE__, __LINE__); } } while(0)

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

MainWindow::MainWindow(DebugLogService* debugLog)
	: m_HWND(nullptr), m_ShouldClose(false), m_debugLog(debugLog){}

MainWindow::~MainWindow(){
	if(m_HWND){
		DestroyWindow(m_HWND);
	}
	m_HWND = nullptr;
	UninitIcon();
}

bool MainWindow::Create(const HINSTANCE hInstance, const int nCmdShow, const APPCONFIG appconfig){
	MAINWINDOW_LOG(LogLevel::Info, "MainWindow の生成を開始します");

	m_width = appconfig.Width;
	m_height = appconfig.Height;
	m_windowedWidth = m_width;
	m_windowedHeight = m_height;
	const bool gameMode = project::LaunchOptions().gameMode;

	// ウィンドウクラス名
	const wchar_t CLASS_NAME[] = L"GameWindowClass";

	// ウィンドウクラス構造体の初期化
	WNDCLASS wc = {};
	wc.lpfnWndProc = StaticWindowProc; // 静的WindowProcを指定
	wc.hInstance = hInstance;
	wc.lpszClassName = CLASS_NAME;

	// ウィンドウクラスの登録
	if(gameMode){
		// 書き出し時に差し替えられる、実行ファイルのアイコン。
		wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(101));
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
	}
	RegisterClass(&wc);

	//ウィンドウサイズの調整
	RECT rc = {0,0,m_width ,m_height};

	DWORD DwStyle = WS_OVERLAPPEDWINDOW;

	//描画領域が1280*720になるようにサイズを調整する
	AdjustWindowRect(&rc, DwStyle, FALSE);

	// Projectを開いている場合はタイトルにProject名を出す。
	std::wstring windowTitle = L"Game Engine";
	if(project::HasProject()){
		const std::string& projectName = project::ActiveManifest().name;
		const std::wstring name = projectName.empty()
			? project::ProjectRoot().filename().wstring()
			: std::filesystem::path(std::u8string(projectName.begin(), projectName.end())).wstring();
		windowTitle = gameMode ? name : name + L" - Game Engine";
	}

	int windowX = 0;
	int windowY = 0;
	if(gameMode){
		// 作業領域の中央。
		RECT work{};
		if(SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)){
			windowX = (std::max)(work.left, (work.left + work.right - (rc.right - rc.left)) / 2);
			windowY = (std::max)(work.top, (work.top + work.bottom - (rc.bottom - rc.top)) / 2);
		}
	}

	// ウィンドウの生成
	m_HWND = CreateWindowEx(
		0,                  // 拡張スタイル
		CLASS_NAME,         // クラス名
		windowTitle.c_str(), // ウィンドウタイトル
		DwStyle,			// ウィンドウスタイル
		windowX, windowY,	// 位置
		rc.right - rc.left,		//ウィンドウの横幅
		rc.bottom - rc.top,		//ウィンドウの高さ
		nullptr,            // 親ウィンドウ
		nullptr,            // メニューハンドル
		hInstance,          // インスタンスハンドル
		this                // lpParam: thisポインタを渡す（WM_NCCREATEで受け取る）
	);

	// ウィンドウ生成失敗時
	if(!m_HWND){
		MAINWINDOW_LOG(LogLevel::Error, "ウィンドウの生成に失敗しました");
		OutputDebugStringA("ウィンドウの生成に失敗しました。\n");
		return false;
	}

	DWORD processId = 0;
	// 1. ウィンドウハンドルからプロセスID（PID）を取得
	GetWindowThreadProcessId(m_HWND, &processId);

	if (processId != 0) {
		// 2. プロセスIDからプロセスハンドルを開く
		HANDLE hProcess = OpenProcess(PROCESS_SET_INFORMATION, FALSE, processId);
		if (hProcess != NULL) {
			// 3. 効率モードを解除
			SetPriorityClass(hProcess, NORMAL_PRIORITY_CLASS);
			CloseHandle(hProcess);
		}
	}

	// ウィンドウの表示
	// --hidden / --background 起動では検証中に前面へ割り込まないようにする。
	const project::WindowLaunchMode launchMode = project::LaunchOptions().windowMode;
	switch(launchMode){
	case project::WindowLaunchMode::Hidden:
		ShowWindow(m_HWND, SW_HIDE);
		MAINWINDOW_LOG(LogLevel::Info, "--hidden 起動: メインウィンドウを表示しません");
		break;
	case project::WindowLaunchMode::Background:
		ShowWindow(m_HWND, SW_SHOWNOACTIVATE);
		SetWindowPos(m_HWND, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		MAINWINDOW_LOG(LogLevel::Info, "--background 起動: メインウィンドウを非アクティブで背面表示します");
		break;
	default:
		ShowWindow(m_HWND, nCmdShow);
		break;
	}
	UpdateWindow(m_HWND);

	// アイコンの設定
	if(!gameMode && FAILED(InitIcon(m_HWND))){
		MAINWINDOW_LOG(LogLevel::Error, "アイコンの初期化に失敗しました");
		OutputDebugStringA("アイコンの初期化に失敗しました。\n");
		return false;
	}
	PollEvents();

	// 画面に入りきらない窓は OS が縮める。頼んだ大きさで描くと、絵が縮んでにじみ、マウスの位置もずれる。
	RECT client{};
	if(GetClientRect(m_HWND, &client) && client.right > 0 && client.bottom > 0){
		m_width = client.right;
		m_height = client.bottom;
	}

	if(appconfig.FullScreen && project::IsInteractiveLaunch()){
		SetBorderlessFullscreen(true);
	}

	MAINWINDOW_LOG(LogLevel::Info, "MainWindow の生成が完了しました");

	return true;
}

void MainWindow::PollEvents(){
	MSG msg = {};
	while(PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)){
		if(msg.message == WM_QUIT){
			m_ShouldClose = true;
		}
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
}

HWND MainWindow::GetHWND() const{
	return m_HWND;
}

bool MainWindow::ShouldClose() const{
	return m_ShouldClose;
}

void MainWindow::SetBorderlessFullscreen(bool enable){
	if(!m_HWND) return;

	if(enable && !m_fullscreen){
		MAINWINDOW_LOG(LogLevel::Info, "ボーダーレスフルスクリーンへ切り替えます");
		m_wpPrev.length = sizeof(WINDOWPLACEMENT);
		GetWindowPlacement(m_HWND, &m_wpPrev);

		MONITORINFO mi = {sizeof(mi)};
		if(GetMonitorInfo(MonitorFromWindow(m_HWND, MONITOR_DEFAULTTONEAREST), &mi)){
			m_width = mi.rcMonitor.right - mi.rcMonitor.left;
			m_height = mi.rcMonitor.bottom - mi.rcMonitor.top;

			// ボーダーレス化
			SetWindowLong(m_HWND, GWL_STYLE, WS_POPUP | WS_VISIBLE);
			SetWindowPos(m_HWND, HWND_TOP,
						 mi.rcMonitor.left, mi.rcMonitor.top,
						 m_width, m_height,
						 SWP_NOOWNERZORDER | SWP_FRAMECHANGED);

			// 前面に出す
			if(project::IsInteractiveLaunch()){
				ShowWindow(m_HWND, SW_SHOW);
				SetForegroundWindow(m_HWND);
			}

			// レンダラーのリサイズ
			if(m_mainRenderer){
				m_mainRenderer->OnResize(m_width, m_height);
			}

			// 必要ならDirectWrite等の再初期化
			// if (m_mainRenderer && m_mainRenderer->GetGraphicsContext()) {
			//     // 再初期化処理
			// }

			m_fullscreen = true;
			SetTimer(m_HWND, 1, 16, NULL); // 16msごと（約60fps）
			MAINWINDOW_LOG(LogLevel::Debug, "ボーダーレスフルスクリーンへの切り替えが完了しました");
		}
	} else if(!enable && m_fullscreen){
		MAINWINDOW_LOG(LogLevel::Info, "ウィンドウ表示へ復帰します");
		// 復帰
		SetWindowLong(m_HWND, GWL_STYLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);

		// クライアントサイズ調整
		m_width = m_windowedWidth;
		m_height = m_windowedHeight;
		RECT rc = {0, 0, m_width, m_height};
		AdjustWindowRect(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX, FALSE);
		int winWidth = rc.right - rc.left;
		int winHeight = rc.bottom - rc.top;

		// 位置とサイズを固定
		SetWindowPos(m_HWND, NULL, m_wpPrev.rcNormalPosition.left, m_wpPrev.rcNormalPosition.top,
					 winWidth, winHeight, SWP_NOZORDER | SWP_FRAMECHANGED);

		if(project::IsInteractiveLaunch()){
			ShowWindow(m_HWND, SW_SHOW);
			SetForegroundWindow(m_HWND);
		}

		// レンダラーのリサイズ
		if(m_mainRenderer){
			m_mainRenderer->OnResize(m_width, m_height);
		}

		m_fullscreen = false;
		KillTimer(m_HWND, 1);
		MAINWINDOW_LOG(LogLevel::Debug, "ウィンドウ表示への復帰が完了しました");
	}
}

void MainWindow::SetDisplayMode(int width, int height, bool fullscreen){
	if(!m_HWND || width <= 0 || height <= 0) return;
	m_windowedWidth = width;
	m_windowedHeight = height;
	if(fullscreen != m_fullscreen){
		SetBorderlessFullscreen(fullscreen);
		return;
	}
	if(fullscreen) return;
	RECT rc = { 0, 0, width, height };
	AdjustWindowRect(&rc, static_cast<DWORD>(GetWindowLongPtr(m_HWND, GWL_STYLE)), FALSE);
	// WM_SIZE が Renderer と ImGui の大きさを合わせる。
	SetWindowPos(m_HWND, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	m_width = width;
	m_height = height;
}

LRESULT CALLBACK MainWindow::StaticWindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam){

	ImGui_ImplWin32_WndProcHandler(hwnd, uMsg, wParam, lParam);

	MainWindow* pThis = nullptr;
	if(uMsg == WM_NCCREATE){

		// lpCreateParamsからthisポインタを取得し、GWLP_USERDATAに保存
		CREATESTRUCT* cs = reinterpret_cast<CREATESTRUCT*>(lParam);
		pThis = static_cast<MainWindow*>(cs->lpCreateParams);
		SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pThis));
	} else{
		// 2回目以降はGWLP_USERDATAから取得
		pThis = reinterpret_cast<MainWindow*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
	}
	if(pThis){
		return pThis->WindowProc(hwnd, uMsg, wParam, lParam);
	}
	return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

LRESULT MainWindow::WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam){

	if(m_inputSystem){
		m_inputSystem->MessageUpdateInput(hwnd, uMsg, wParam, lParam);
	}

	switch(uMsg){
		case WM_SETICON:
			MAINWINDOW_LOG(LogLevel::Trace, "WM_SETICON を受信しました");
			OutputDebugStringA(("SetIcon wParam:" + std::to_string(wParam) + " lParam:" + std::to_string(lParam) + "\n").c_str());
			break;
		case WM_DESTROY:
			MAINWINDOW_LOG(LogLevel::Info, "ウィンドウ破棄を開始します");
			PostQuitMessage(0);
			return 0;

		case WM_ENTERSIZEMOVE:
			m_resizing = true;
			MAINWINDOW_LOG(LogLevel::Trace, "ウィンドウのサイズ変更を開始します");
			break;

		case WM_EXITSIZEMOVE:
			m_resizing = false;
			MAINWINDOW_LOG(LogLevel::Trace, "ウィンドウのサイズ変更を終了します");
			if (m_mainRenderer) {
				m_mainRenderer->OnResize(m_pendingWidth, m_pendingHeight);
				if (m_imguiSystem) {
					m_imguiSystem->OnResize();
				}
			}
			break;

		case WM_SIZE:
			if(LOWORD(lParam) != 0 && HIWORD(lParam) != 0){
				m_pendingWidth = LOWORD(lParam);
				m_pendingHeight = HIWORD(lParam);
			}

			if(m_resizing){

				break;

			} else if (m_mainRenderer) {

				m_mainRenderer->OnResize(m_pendingWidth, m_pendingHeight);
				if (m_imguiSystem) {
					m_imguiSystem->OnResize();
				}
			}
			break;

		case WM_KEYDOWN:
			if(wParam == VK_F11){
				MAINWINDOW_LOG(LogLevel::Debug, "F11 によるフルスクリーン切り替えを要求しました");
				SetBorderlessFullscreen(!m_fullscreen);
			}
			// エディタの ESC は、ゲームが留めたカーソルを放すだけ。名前変更の取り消しや試遊中のポーズにも使うので、終了はしない (Ctrl+Q)。
			if(wParam == VK_ESCAPE && !project::LaunchOptions().gameMode && m_inputSystem) m_inputSystem->SuspendCursorLock();
			break;
		case WM_SYSKEYDOWN:
			if(wParam == VK_RETURN && project::LaunchOptions().gameMode && (lParam & 0x40000000) == 0){ // Alt+Enter
				SetBorderlessFullscreen(!m_fullscreen);
				return 0;
			}
			break;
		case WM_SYSCHAR:
			if(wParam == VK_RETURN && project::LaunchOptions().gameMode) return 0; // 警告音を鳴らさない
			break;
		case WM_SYSCOMMAND:
			// Alt 単独でシステムメニューに入るとゲームが止まって見える。
			if((wParam & 0xFFF0) == SC_KEYMENU && project::LaunchOptions().gameMode) return 0;
			break;
		case WM_CLOSE://ウィンドウを閉じたい
			if(!project::IsInteractiveLaunch() ||
				project::LaunchOptions().gameMode ||
				project::LaunchOptions().quitAfterFrames != 0 ||
				project::LaunchOptions().quitAfterSeconds > 0.0){
				// 自動検証 / 外部制御起動では確認ダイアログで停止させない。
				MAINWINDOW_LOG(LogLevel::Info, "非対話起動のため確認なしで終了します");
				DestroyWindow(hwnd);
				break;
			}
			MAINWINDOW_LOG(LogLevel::Info, "ウィンドウ終了確認ダイアログを表示します");
			if(IDOK == MessageBox(hwnd, L"本当に終了してよろしいですか？", L"確認", MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONQUESTION)){	//OKが押された
				MAINWINDOW_LOG(LogLevel::Info, "ウィンドウ終了が承認されました");
				DestroyWindow(hwnd);//終了する手続きをリクエスト
			} else{//キャンセル
				MAINWINDOW_LOG(LogLevel::Debug, "ウィンドウ終了がキャンセルされました");
				return 0;
			}
			break;
	}
	return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

#undef MAINWINDOW_LOG
