// =======================================================================
//
// HubMain.cpp
//
// GameEngineHub.exe のエントリポイント。Win32 Window + D3D11 + Dear ImGui。
//
//   GameEngineHub.exe                         通常起動 (UI)
//   GameEngineHub.exe --modules <projectRoot> そのProjectのModules画面で起動
//   GameEngineHub.exe --new-project [template] New Project ダイアログで起動
//   GameEngineHub.exe --engines               Engines 画面で起動
//   GameEngineHub.exe --build <Debug|Release> Engines 画面でエンジンのビルドを始める
//   GameEngineHub.exe --create <template> <名前> UI を出さずに、保存先フォルダへ Project を作る
//   GameEngineHub.exe --capture <bmp> [秒]    窓を出さずに描き、画面を保存して終わる
//   GameEngineHub.exe --self-test <dir> ...   UI無しの動作確認 (HubSelfTest.cpp)
//
// =======================================================================
#include "HubApp.h"
#include "HubPlatform.h"
#include "HubSelfTest.h"
#include "HubSettings.h"
#include "HubText.h"
#include "ModuleCatalog.h"
#include "ProjectOps.h"
#include "TemplateCatalog.h"

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <Windows.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swapChain = nullptr;
ID3D11RenderTargetView* g_renderTarget = nullptr;
UINT g_resizeWidth = 0;
UINT g_resizeHeight = 0;
bool g_occluded = false;

void CreateRenderTarget() {
	ID3D11Texture2D* backBuffer = nullptr;
	if(SUCCEEDED(g_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) && backBuffer){
		g_device->CreateRenderTargetView(backBuffer, nullptr, &g_renderTarget);
		backBuffer->Release();
	}
}

void CleanupRenderTarget() {
	if(g_renderTarget){
		g_renderTarget->Release();
		g_renderTarget = nullptr;
	}
}

bool CreateDeviceD3D(HWND hwnd) {
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferCount = 2;
	desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.BufferDesc.RefreshRate.Numerator = 60;
	desc.BufferDesc.RefreshRate.Denominator = 1;
	desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.OutputWindow = hwnd;
	desc.SampleDesc.Count = 1;
	desc.Windowed = TRUE;
	desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

	const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
	D3D_FEATURE_LEVEL obtained{};
	HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
		D3D11_SDK_VERSION, &desc, &g_swapChain, &g_device, &obtained, &g_context);
	if(hr == DXGI_ERROR_UNSUPPORTED){
		hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
			D3D11_SDK_VERSION, &desc, &g_swapChain, &g_device, &obtained, &g_context);
	}
	if(FAILED(hr)) return false;
	CreateRenderTarget();
	return true;
}

void CleanupDeviceD3D() {
	CleanupRenderTarget();
	if(g_swapChain){ g_swapChain->Release(); g_swapChain = nullptr; }
	if(g_context){ g_context->Release(); g_context = nullptr; }
	if(g_device){ g_device->Release(); g_device = nullptr; }
}

// 今の Back Buffer (RGBA8) を 32bit BMP で保存する。
bool SaveBackBuffer(const std::filesystem::path& file) {
	ID3D11Texture2D* source = nullptr;
	if(FAILED(g_swapChain->GetBuffer(0, IID_PPV_ARGS(&source)))) return false;
	D3D11_TEXTURE2D_DESC desc{};
	source->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.MiscFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D* staging = nullptr;
	bool ok = SUCCEEDED(g_device->CreateTexture2D(&desc, nullptr, &staging));
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(ok){
		g_context->CopyResource(staging, source);
		ok = SUCCEEDED(g_context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
	}
	if(ok){
		BITMAPFILEHEADER header{};
		BITMAPINFOHEADER info{};
		info.biSize = sizeof(info);
		info.biWidth = static_cast<LONG>(desc.Width);
		info.biHeight = -static_cast<LONG>(desc.Height); // 上から下へ
		info.biPlanes = 1;
		info.biBitCount = 32;
		header.bfType = 0x4D42;
		header.bfOffBits = sizeof(header) + sizeof(info);
		header.bfSize = header.bfOffBits + desc.Width * desc.Height * 4;
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
		stream.write(reinterpret_cast<const char*>(&info), sizeof(info));
		std::vector<char> row(desc.Width * 4);
		for(UINT y = 0; y < desc.Height; ++y){
			const char* pixels = static_cast<const char*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
			for(UINT x = 0; x < desc.Width; ++x){
				row[x * 4 + 0] = pixels[x * 4 + 2];
				row[x * 4 + 1] = pixels[x * 4 + 1];
				row[x * 4 + 2] = pixels[x * 4 + 0];
				row[x * 4 + 3] = static_cast<char>(255);
			}
			stream.write(row.data(), static_cast<std::streamsize>(row.size()));
		}
		g_context->Unmap(staging, 0);
		ok = static_cast<bool>(stream);
	}
	if(staging) staging->Release();
	source->Release();
	return ok;
}

LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	if(ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return true;
	switch(msg){
		case WM_SIZE:
			if(wParam == SIZE_MINIMIZED) return 0;
			g_resizeWidth = LOWORD(lParam);
			g_resizeHeight = HIWORD(lParam);
			return 0;
		case WM_GETMINMAXINFO: {
			auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
			info->ptMinTrackSize.x = 900;
			info->ptMinTrackSize.y = 560;
			return 0;
		}
		case WM_SYSCOMMAND:
			if((wParam & 0xfff0) == SC_KEYMENU) return 0;
			break;
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ApplyHubStyle(float scale) {
	ImGuiStyle& style = ImGui::GetStyle();
	ImGui::StyleColorsDark(&style);
	style.WindowRounding = 6.0f;
	style.ChildRounding = 6.0f;
	style.FrameRounding = 5.0f;
	style.PopupRounding = 6.0f;
	style.GrabRounding = 4.0f;
	style.TabRounding = 5.0f;
	style.ScrollbarRounding = 8.0f;
	style.FramePadding = ImVec2(10, 6);
	style.ItemSpacing = ImVec2(10, 8);
	style.ItemInnerSpacing = ImVec2(8, 6);
	style.CellPadding = ImVec2(8, 5);
	style.WindowPadding = ImVec2(16, 14);
	style.ScrollbarSize = 12.0f;
	style.FrameBorderSize = 0.0f;
	style.WindowBorderSize = 1.0f;
	style.PopupBorderSize = 1.0f;

	ImVec4* c = style.Colors;
	const ImVec4 bg(0.105f, 0.11f, 0.125f, 1.0f);
	const ImVec4 panel(0.135f, 0.14f, 0.16f, 1.0f);
	const ImVec4 frame(0.17f, 0.18f, 0.205f, 1.0f);
	const ImVec4 accent(0.33f, 0.58f, 0.98f, 1.0f);
	c[ImGuiCol_Text] = ImVec4(0.90f, 0.91f, 0.94f, 1.0f);
	c[ImGuiCol_TextDisabled] = ImVec4(0.45f, 0.47f, 0.52f, 1.0f);
	c[ImGuiCol_WindowBg] = bg;
	c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
	c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.125f, 0.145f, 0.98f);
	c[ImGuiCol_Border] = ImVec4(0.22f, 0.23f, 0.27f, 1.0f);
	c[ImGuiCol_FrameBg] = frame;
	c[ImGuiCol_FrameBgHovered] = ImVec4(0.21f, 0.22f, 0.26f, 1.0f);
	c[ImGuiCol_FrameBgActive] = ImVec4(0.24f, 0.26f, 0.31f, 1.0f);
	c[ImGuiCol_TitleBg] = panel;
	c[ImGuiCol_TitleBgActive] = panel;
	c[ImGuiCol_MenuBarBg] = panel;
	c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
	c[ImGuiCol_ScrollbarGrab] = ImVec4(0.25f, 0.26f, 0.30f, 1.0f);
	c[ImGuiCol_CheckMark] = accent;
	c[ImGuiCol_SliderGrab] = accent;
	c[ImGuiCol_Button] = ImVec4(0.20f, 0.21f, 0.245f, 1.0f);
	c[ImGuiCol_ButtonHovered] = ImVec4(0.26f, 0.28f, 0.33f, 1.0f);
	c[ImGuiCol_ButtonActive] = ImVec4(0.30f, 0.33f, 0.40f, 1.0f);
	c[ImGuiCol_Header] = ImVec4(0.20f, 0.30f, 0.48f, 0.85f);
	c[ImGuiCol_HeaderHovered] = ImVec4(0.22f, 0.27f, 0.36f, 1.0f);
	c[ImGuiCol_HeaderActive] = ImVec4(0.24f, 0.36f, 0.56f, 1.0f);
	c[ImGuiCol_Separator] = ImVec4(0.22f, 0.23f, 0.27f, 1.0f);
	c[ImGuiCol_TableHeaderBg] = panel;
	c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
	c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.025f);
	c[ImGuiCol_TableBorderLight] = ImVec4(0.19f, 0.20f, 0.23f, 1.0f);
	c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
	c[ImGuiCol_NavCursor] = accent;

	style.ScaleAllSizes(scale);
	style.FontScaleDpi = scale;
}

void LoadFonts(const std::filesystem::path& engineRoot) {
	ImGuiIO& io = ImGui::GetIO();
	std::vector<std::filesystem::path> candidates;
	// Engine と同じフォント (Asset/Font/NotoSansJP-Regular.ttf) を優先する。
	if(!engineRoot.empty()) candidates.push_back(engineRoot / L"Asset" / L"Font" / L"NotoSansJP-Regular.ttf");
	candidates.push_back(hub::CurrentExecutablePath().parent_path() / L"Fonts" / L"NotoSansJP-Regular.ttf");
	wchar_t windows[MAX_PATH] = {};
	GetWindowsDirectoryW(windows, MAX_PATH);
	candidates.push_back(std::filesystem::path(windows) / L"Fonts" / L"YuGothM.ttc");
	candidates.push_back(std::filesystem::path(windows) / L"Fonts" / L"meiryo.ttc");
	candidates.push_back(std::filesystem::path(windows) / L"Fonts" / L"msgothic.ttc");

	for(const auto& candidate : candidates){
		std::error_code ec;
		if(!std::filesystem::is_regular_file(candidate, ec)) continue;
		ImFontConfig config;
		config.OversampleH = 2;
		if(io.Fonts->AddFontFromFileTTF(hub::PathToUtf8(candidate).c_str(), 17.0f, &config, io.Fonts->GetGlyphRangesJapanese())) return;
	}
	io.Fonts->AddFontDefault();
}

std::vector<std::wstring> CommandLineArguments() {
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::vector<std::wstring> result;
	for(int i = 1; i < argc; ++i) result.emplace_back(argv[i]);
	LocalFree(argv);
	return result;
}

// 一覧へは、開いている Hub が自分で足す (HubSettings::DiscoverProjects)。だから Hub.yaml は書き換えない。
int CreateFromCommandLine(const std::string& templateName, const std::string& name) {
	const auto say = [](const std::string& line, int code){
		if(AttachConsole(ATTACH_PARENT_PROCESS) || GetStdHandle(STD_OUTPUT_HANDLE)){
			DWORD written = 0;
			WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), (line + "\n").c_str(), static_cast<DWORD>(line.size() + 1), &written, nullptr);
		}
		return code;
	};
	hub::HubSettings settings;
	std::string error;
	if(!hub::LoadSettings(hub::SettingsFilePath(), settings, &error)) return say(error, 1);
	const hub::EngineInstall* engine = settings.DefaultEngine();
	if(!engine) return say("No engine registered", 1);
	hub::CreateProjectRequest request;
	request.name = name;
	request.location = settings.lastProjectLocation;
	for(const auto& candidate : hub::LoadTemplates(hub::EffectiveEngineRoot(*engine))) if(candidate.name == templateName) request.templateDirectory = candidate.directory;
	if(!request.templateDirectory) return say("No such template: " + templateName, 1);
	hub::CatalogCache catalogs(hub::SettingsDirectory() / L"Catalogs");
	const hub::CatalogEntry& entry = catalogs.RequestBlocking(*engine);
	if(entry.state == hub::CatalogState::Ready){
		request.catalog = &entry.catalog;
		request.engineVersion = entry.catalog.engineVersion;
	}
	const hub::CreateProjectResult created = hub::CreateProject(request);
	return created.ok ? say("Created " + hub::PathToUtf8(created.root), 0) : say(created.error, 1);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
	const std::vector<std::wstring> arguments = CommandLineArguments();
	if(!arguments.empty() && arguments.front() == L"--self-test"){
		return hub::RunSelfTest(arguments);
	}
	if(arguments.size() == 3 && arguments.front() == L"--create"){
		CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		return CreateFromCommandLine(hub::PathToUtf8(arguments[1]), hub::PathToUtf8(arguments[2]));
	}

	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
	ImGui_ImplWin32_EnableDpiAwareness();

	const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));

	WNDCLASSEXW windowClass{ sizeof(windowClass), CS_CLASSDC, WndProc, 0, 0, instance,
		LoadIconW(instance, MAKEINTRESOURCEW(1)), LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"GameEngineHubWindow", nullptr };
	if(!windowClass.hIcon) windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
	RegisterClassExW(&windowClass);
	const int width = static_cast<int>(1180 * scale);
	const int height = static_cast<int>(720 * scale);
	HWND hwnd = CreateWindowW(windowClass.lpszClassName, L"GameEngine Hub", WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, nullptr, instance, nullptr);

	// ダークタイトルバー (Windows 10 20H1+)。
	const BOOL dark = TRUE;
	DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

	if(!CreateDeviceD3D(hwnd)){
		CleanupDeviceD3D();
		MessageBoxW(hwnd, L"Direct3D 11 device creation failed.", L"GameEngine Hub", MB_ICONERROR);
		UnregisterClassW(windowClass.lpszClassName, instance);
		return 1;
	}

	// `--capture <file.bmp> [seconds]`: 窓を出さずに描き、画面を保存して終わる (動作確認用)。
	std::filesystem::path capturePath;
	double captureSeconds = 1.0;
	for(size_t i = 0; i + 1 < arguments.size(); ++i){
		if(arguments[i] != L"--capture") continue;
		capturePath = std::filesystem::absolute(arguments[i + 1]);
		if(i + 2 < arguments.size() && _wtof(arguments[i + 2].c_str()) > 0.0) captureSeconds = _wtof(arguments[i + 2].c_str());
		showCommand = SW_HIDE;
	}

	ShowWindow(hwnd, showCommand == SW_SHOWDEFAULT ? SW_SHOWNORMAL : showCommand);
	UpdateWindow(hwnd);

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	static std::string iniPath = hub::PathToUtf8(hub::SettingsDirectory() / L"HubLayout.ini");
	{
		std::error_code ec;
		std::filesystem::create_directories(hub::SettingsDirectory(), ec);
	}
	io.IniFilename = iniPath.c_str();

	ApplyHubStyle(scale);
	ImGui_ImplWin32_Init(hwnd);
	ImGui_ImplDX11_Init(g_device, g_context);

	auto app = std::make_unique<hub::HubApp>(hwnd, hub::SettingsFilePath());
	app->SetDevice(g_device);
	LoadFonts(app->PreferredEngineRoot());
	for(size_t i = 0; i + 1 < arguments.size(); ++i){
		if(arguments[i] == L"--modules") app->OpenModulesFor(std::filesystem::absolute(arguments[i + 1]));
	}
	for(size_t i = 0; i < arguments.size(); ++i){
		if(arguments[i] != L"--new-project") continue;
		const bool hasName = i + 1 < arguments.size() && arguments[i + 1].rfind(L"--", 0) != 0;
		app->OpenNewProject(hasName ? hub::Narrow(arguments[i + 1]) : std::string{});
	}

	for(size_t i = 0; i < arguments.size(); ++i){
		if(arguments[i] == L"--engines") app->OpenEngines();
		if(arguments[i] == L"--build" && i + 1 < arguments.size()) app->BuildEngine(hub::Narrow(arguments[i + 1]));
	}

	const float clear[4] = { 0.105f, 0.11f, 0.125f, 1.0f };
	bool done = false;
	int exitCode = 0;
	while(!done){
		MSG msg;
		while(PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)){
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
			if(msg.message == WM_QUIT) done = true;
		}
		if(done) break;

		if(g_occluded && capturePath.empty() && g_swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED){
			Sleep(10);
			continue;
		}
		g_occluded = false;

		if(g_resizeWidth != 0 && g_resizeHeight != 0){
			CleanupRenderTarget();
			g_swapChain->ResizeBuffers(0, g_resizeWidth, g_resizeHeight, DXGI_FORMAT_UNKNOWN, 0);
			g_resizeWidth = g_resizeHeight = 0;
			CreateRenderTarget();
		}

		ImGui_ImplDX11_NewFrame();
		ImGui_ImplWin32_NewFrame();
		ImGui::NewFrame();
		app->Draw();
		ImGui::Render();

		g_context->OMSetRenderTargets(1, &g_renderTarget, nullptr);
		g_context->ClearRenderTargetView(g_renderTarget, clear);
		ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

		if(!capturePath.empty() && ImGui::GetTime() >= captureSeconds){
			exitCode = SaveBackBuffer(capturePath) ? 0 : 1;
			break;
		}
		const HRESULT hr = g_swapChain->Present(1, 0);
		g_occluded = hr == DXGI_STATUS_OCCLUDED;
	}

	app.reset();
	ImGui_ImplDX11_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();

	CleanupDeviceD3D();
	DestroyWindow(hwnd);
	UnregisterClassW(windowClass.lpszClassName, instance);
	CoUninitialize();
	return exitCode;
}
