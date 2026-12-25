// =======================================================================
//
// GeneratedShaderLibrary.cpp
//
// =======================================================================
#include "GeneratedShaderLibrary.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

#include <d3dcompiler.h>

#include "DebugTools/DebugSystem.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/ShaderText/ShaderSource.h"

namespace {

namespace fs = std::filesystem;

constexpr char kMagic[4] = {'P', 'G', 'S', '1'};
constexpr unsigned kFlags = D3DCOMPILE_OPTIMIZATION_LEVEL3;

bool ReadFile(const fs::path& path, std::string& text){
	std::ifstream file(path, std::ios::binary);
	if(!file) return false;
	text.assign(std::istreambuf_iterator<char>(file), {});
	return true;
}

fs::path CacheFile(const fs::path& root, const std::string& key){
	char name[32]{};
	std::snprintf(name, sizeof(name), "%016llx.cso", static_cast<unsigned long long>(shadertext::HashText(key)));
	return root / name;
}

// 先頭: 印、HLSL の Hash、鍵の長さ、鍵。続きが Bytecode。
bool LoadCache(const fs::path& path, const std::string& key, std::uint64_t& content, std::string& bytecode){
	std::string data;
	if(!ReadFile(path, data)) return false;
	std::uint32_t length = 0;
	constexpr std::size_t head = sizeof(kMagic) + sizeof(content) + sizeof(length);
	if(data.size() < head || std::memcmp(data.data(), kMagic, sizeof(kMagic)) != 0) return false;
	std::memcpy(&content, data.data() + sizeof(kMagic), sizeof(content));
	std::memcpy(&length, data.data() + sizeof(kMagic) + sizeof(content), sizeof(length));
	if(length != key.size() || data.size() <= head + length || data.compare(head, length, key) != 0) return false;
	bytecode = data.substr(head + length);
	return true;
}

void SaveCache(const fs::path& path, const std::string& key, std::uint64_t content, const std::vector<char>& bytecode){
	std::error_code error;
	fs::create_directories(path.parent_path(), error);
	fs::path temporary = path;
	temporary += L".tmp";
	{
		std::ofstream file(temporary, std::ios::binary);
		if(!file) return;   // 書けない場所に置かれたゲーム。毎回作るだけで、絵は変わらない
		const std::uint32_t length = static_cast<std::uint32_t>(key.size());
		file.write(kMagic, sizeof(kMagic));
		file.write(reinterpret_cast<const char*>(&content), sizeof(content));
		file.write(reinterpret_cast<const char*>(&length), sizeof(length));
		file.write(key.data(), static_cast<std::streamsize>(key.size()));
		file.write(bytecode.data(), static_cast<std::streamsize>(bytecode.size()));
		if(!file) return;
	}
	fs::rename(temporary, path, error);
	if(error) fs::remove(temporary, error);
}

constexpr const char* Target(bool vertex){ return vertex ? "vs_5_0" : "ps_5_0"; }

bool CompileNow(const std::string& text, bool vertex, std::vector<char>& bytecode, std::string& error){
	Microsoft::WRL::ComPtr<ID3DBlob> code;
	Microsoft::WRL::ComPtr<ID3DBlob> messages;
	if(FAILED(D3DCompile(text.data(), text.size(), "Generated", nullptr, nullptr, "main", Target(vertex), kFlags, 0,
		code.GetAddressOf(), messages.GetAddressOf()))){
		error = messages ? std::string(static_cast<const char*>(messages->GetBufferPointer())) : "shader compile failed";
		return false;
	}
	const char* bytes = static_cast<const char*>(code->GetBufferPointer());
	bytecode.assign(bytes, bytes + code->GetBufferSize());
	return true;
}

} // namespace

fs::path GeneratedShaderLibrary::CacheRoot() const { return project::EngineRoot() / L"Library" / m_folder; }

bool GeneratedShaderLibrary::ReadSource(const std::string& path, std::string& text){
	return ReadFile(project::EngineRoot() / "Source" / "Shader" / project::PathFromEngineString(path), text);
}

bool GeneratedShaderLibrary::Create(Entry& entry, const void* bytes, std::size_t size){
	if(entry.vertex){
		Microsoft::WRL::ComPtr<ID3D11VertexShader> shader;
		if(FAILED(m_device->CreateVertexShader(bytes, size, nullptr, shader.GetAddressOf()))) return false;
		entry.vertexShader = std::move(shader);
		return true;
	}
	Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
	if(FAILED(m_device->CreatePixelShader(bytes, size, nullptr, shader.GetAddressOf()))) return false;
	entry.shader = std::move(shader);
	return true;
}

bool GeneratedShaderLibrary::Accept(const std::string& key, Entry& entry, bool ok, const std::vector<char>& bytecode, const std::string& error){
	entry.failed = !ok || !Create(entry, bytecode.data(), bytecode.size());
	entry.error = ok ? std::string{} : error;
	if(entry.failed){
		if(m_debug) m_debug->LOG_ERROR(m_label + ": shader compile failed\n" + error);
		return false;
	}
	SaveCache(CacheFile(CacheRoot(), key), key, entry.content, bytecode);
	return true;
}

void GeneratedShaderLibrary::Request(const std::string& key, Entry& entry, bool wait){
	std::string error;
	std::string text = entry.writer(error);
	const std::uint64_t content = shadertext::HashText(text);
	if(!text.empty() && entry.Made() && content == entry.content) return;   // 関係のないファイルが変わっただけ

	std::uint64_t cached = 0;
	std::string bytecode;
	if(LoadCache(CacheFile(CacheRoot(), key), key, cached, bytecode) && (text.empty() || cached == content)){
		if(Create(entry, bytecode.data(), bytecode.size())){
			entry.content = cached;
			entry.failed = false;
			entry.error.clear();
			return;
		}
	}
	if(text.empty()){
		entry.failed = true;
		entry.error = error;
		if(m_debug) m_debug->LOG_WARNING(m_label + ": " + error);
		return;
	}
	entry.content = content;
	if(wait){
		std::vector<char> code;
		const bool ok = CompileNow(text, entry.vertex, code, error);
		(void)Accept(key, entry, ok, code, error);
		return;
	}
	graphics::ShaderCompileRequest request;
	request.key = key;
	request.text = std::move(text);
	request.target = Target(entry.vertex);
	request.flags = kFlags;
	std::erase_if(m_pending, [&](const graphics::ShaderCompileRequest& other){ return other.key == key; });
	m_pending.push_back(std::move(request));
}

Microsoft::WRL::ComPtr<ID3D11PixelShader> GeneratedShaderLibrary::Find(const std::string& key) const {
	const auto found = m_entries.find(key);
	return found == m_entries.end() ? nullptr : found->second.shader;
}

GeneratedShaderLibrary::Entry& GeneratedShaderLibrary::FindEntry(const std::string& key, const Writer& writer, bool wait, bool vertex){
	auto found = m_entries.find(key);
	if(found == m_entries.end()){
		found = m_entries.emplace(key, Entry{}).first;
		found->second.writer = writer;
		found->second.vertex = vertex;
		Request(key, found->second, wait);
	}
	return found->second;
}

Microsoft::WRL::ComPtr<ID3D11PixelShader> GeneratedShaderLibrary::Find(const std::string& key, const Writer& writer, bool wait){
	return m_device ? FindEntry(key, writer, wait, false).shader : nullptr;
}

Microsoft::WRL::ComPtr<ID3D11VertexShader> GeneratedShaderLibrary::FindVertex(const std::string& key, const Writer& writer, bool wait){
	return m_device ? FindEntry(key, writer, wait, true).vertexShader : nullptr;
}

bool GeneratedShaderLibrary::Failed(const std::string& key) const {
	const auto found = m_entries.find(key);
	return found != m_entries.end() && found->second.failed;
}

const std::string& GeneratedShaderLibrary::Error(const std::string& key) const {
	static const std::string none;
	const auto found = m_entries.find(key);
	return found == m_entries.end() ? none : found->second.error;
}

bool GeneratedShaderLibrary::Update(ID3D11Device* device, DebugLogService* debug){
	m_device = device;
	m_debug = debug;
	if(!device) return false;

	bool changed = false;
	if(m_batch && m_batch->Done()){
		for(graphics::ShaderCompileResult& result : m_batch->TakeResults()){
			(void)Accept(result.key, m_entries[result.key], result.ok, result.bytecode, result.error);
			changed = true;
		}
	}
	if(m_sourceChanged){
		m_sourceChanged = false;
		for(auto& [key, entry] : m_entries) if(entry.writer) Request(key, entry, false);
	}
	if(!m_pending.empty() && (!m_batch || !m_batch->Active())){
		if(!m_batch) m_batch = std::make_unique<graphics::ShaderCompileBatch>();
		m_batch->Start(std::move(m_pending), true);
		m_pending.clear();
	}
	return changed;
}

bool GeneratedShaderLibrary::Precompile(const std::string& key, const Writer& writer, const fs::path& cache, std::vector<std::string>& errors, bool vertex){
	std::string error;
	const std::string text = writer(error);
	if(text.empty()){
		errors.push_back(error);
		return false;
	}
	const std::uint64_t content = shadertext::HashText(text);
	const fs::path file = CacheFile(cache, key);
	std::uint64_t cached = 0;
	std::string bytecode;
	if(LoadCache(file, key, cached, bytecode) && cached == content) return false;
	std::vector<char> code;
	if(!CompileNow(text, vertex, code, error)){
		errors.push_back(error);
		return false;
	}
	SaveCache(file, key, content, code);
	return true;
}
