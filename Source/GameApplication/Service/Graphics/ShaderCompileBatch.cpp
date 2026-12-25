// =======================================================================
//
// ShaderCompileBatch.cpp
//
// =======================================================================
#include "Graphics/ShaderCompileBatch.h"

#include <windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>

namespace graphics {

namespace {

std::mutex g_progressMutex;
ShaderCompileProgress g_progress;

void AddProgress(size_t finished, size_t total){
	std::lock_guard lock(g_progressMutex);
	g_progress.finished += finished;
	g_progress.total += total;
	if(g_progress.finished >= g_progress.total) g_progress = {}; // 全部終わったら数え直す
}

// 標準の Include は、最初のファイルのフォルダしか基準にしない。include の中の include も、書いてあるファイルから探す (fxc と同じ)。
class IncludeFiles final : public ID3DInclude {
public:
	explicit IncludeFiles(const std::filesystem::path& source) : m_root(source.parent_path()){}
	HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID parent, LPCVOID* data, UINT* bytes) override {
		const auto from = m_files.find(parent);
		for(const std::filesystem::path& directory : {from != m_files.end() ? from->second.directory : m_root, m_root}){
			const std::filesystem::path path = (directory / name).lexically_normal();
			std::ifstream file(path, std::ios::binary);
			if(!file) continue;
			auto text = std::make_unique<std::string>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
			if(text->empty()) *text = "\n";
			*data = text->data();
			*bytes = static_cast<UINT>(text->size());
			m_files[*data] = {path.parent_path(), std::move(text)};
			return S_OK;
		}
		return E_FAIL;
	}
	HRESULT STDMETHODCALLTYPE Close(LPCVOID) override { return S_OK; }   // 解析が終わるまで持っておく

private:
	struct File { std::filesystem::path directory; std::unique_ptr<std::string> text; };
	std::filesystem::path m_root;
	std::map<const void*, File> m_files;
};

ShaderCompileResult Compile(const ShaderCompileRequest& request){
	ShaderCompileResult result;
	result.key = request.key;
	const auto start = std::chrono::steady_clock::now();
	Microsoft::WRL::ComPtr<ID3DBlob> code;
	Microsoft::WRL::ComPtr<ID3DBlob> errors;
	IncludeFiles includes(request.source);
	const HRESULT hr = !request.text.empty()
		? D3DCompile(request.text.data(), request.text.size(), request.key.c_str(), nullptr, nullptr,
			"main", request.target.c_str(), request.flags, 0, code.GetAddressOf(), errors.GetAddressOf())
		: D3DCompileFromFile(request.source.c_str(), nullptr, &includes,
		"main", request.target.c_str(), request.flags, 0, code.GetAddressOf(), errors.GetAddressOf());
	if(SUCCEEDED(hr) && code){
		const char* bytes = static_cast<const char*>(code->GetBufferPointer());
		result.bytecode.assign(bytes, bytes + code->GetBufferSize());
		result.ok = true;
	} else if(errors && errors->GetBufferSize() > 0){
		result.error.assign(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize());
		while(!result.error.empty() && result.error.back() == '\0') result.error.pop_back();
	} else{
		result.error = "D3DCompileFromFile failed (HRESULT " + std::to_string(static_cast<unsigned long>(hr)) + ")";
	}
	result.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	return result;
}

} // namespace

ShaderCompileProgress BackgroundShaderProgress(){
	std::lock_guard lock(g_progressMutex);
	return g_progress;
}

ShaderCompileBatch::~ShaderCompileBatch(){
	m_cancel.store(true);
	Join();
}

bool ShaderCompileBatch::Start(std::vector<ShaderCompileRequest> requests, bool background){
	if(Active() || requests.empty()) return false;
	m_requests = std::move(requests);
	m_results.clear();
	m_results.resize(m_requests.size());
	m_next.store(0);
	m_finished.store(0);
	if(background) AddProgress(0, m_requests.size());

	// 裏で動かすときは CPU を半分空けておく。
	const size_t cores = (std::max<size_t>)(1, std::thread::hardware_concurrency());
	const size_t limit = background ? (std::max<size_t>)(1, cores / 2) : cores;
	const size_t count = (std::min)(limit, m_requests.size());
	for(size_t i = 0; i < count; ++i){
		try{
			m_threads.emplace_back([this, background](){
				if(background) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
				Work(background);
			});
		} catch(const std::system_error&){
			break;
		}
	}
	if(m_threads.empty()) Work(background); // Thread を作れなければその場で行う
	return true;
}

void ShaderCompileBatch::Work(bool background){
	for(;;){
		const size_t index = m_next.fetch_add(1);
		if(index >= m_requests.size()) return;
		ShaderCompileResult& result = m_results[index];
		if(m_cancel.load()){
			result.key = m_requests[index].key;
			result.error = "cancelled";
		} else{
			try{
				result = Compile(m_requests[index]);
			} catch(const std::exception& e){
				result.key = m_requests[index].key;
				result.error = e.what();
			}
		}
		if(background) AddProgress(1, 0);
		m_finished.fetch_add(1, std::memory_order_release);
	}
}

void ShaderCompileBatch::Join(){
	for(std::thread& thread : m_threads){
		if(thread.joinable()) thread.join();
	}
	m_threads.clear();
}

std::vector<ShaderCompileResult> ShaderCompileBatch::TakeResults(){
	Join();
	std::vector<ShaderCompileResult> results = std::move(m_results);
	m_results.clear();
	m_requests.clear();
	return results;
}

} // namespace graphics
