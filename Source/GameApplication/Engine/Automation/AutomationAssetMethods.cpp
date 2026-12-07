// =======================================================================
//
// AutomationAssetMethods.cpp
//
// assets.* JSON-RPC メソッド (ISSUE-054 Asset Hot Reload)。
//
//   assets.hotReload.status {since?}
//       {available, enabled, batches, reloads, failures, pending, lastSeq, roots: [...],
//        records: [{seq, kind, path, guid, ok, message, ms}]}   records は seq > since のもの (既定 0 = 全部)
//   assets.hotReload.set {enabled}
//       有効/無効を切り替える。無効の間に溜まった変更は、有効にしたときに反映する。返り値は status と同じ。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"

#include "Assets/AssetHotReloadService.h"

namespace automation {
namespace {

Json StatusJson(AssetHotReloadService& service, std::uint64_t since){
	const AssetHotReloadService::Status status = service.GetStatus();
	Json records = Json::array();
	for(const AssetHotReloadService::Record& record : service.RecordsSince(since)){
		records.push_back(Json{
			{ "seq", record.seq }, { "kind", record.kind }, { "path", record.path }, { "guid", record.guid },
			{ "ok", record.ok }, { "message", record.message }, { "ms", record.milliseconds },
		});
	}
	return Json{
		{ "available", status.initialized },
		{ "enabled", status.enabled },
		{ "batches", status.batches },
		{ "reloads", status.reloads },
		{ "failures", status.failures },
		{ "pending", status.pending },
		{ "lastSeq", status.lastSeq },
		{ "roots", service.WatchedRoots() },
		{ "records", records },
	};
}

} // namespace

const std::vector<std::string>& AssetMethodNames(){
	static const std::vector<std::string> names{ "assets.hotReload.status", "assets.hotReload.set" };
	return names;
}

std::optional<MethodResult> DispatchAssetMethod(const std::string& method, const Json& params){
	if(method.rfind("assets.", 0) != 0) return std::nullopt;
	AssetHotReloadService* service = AssetHotReloadService::Active();
	if(!service) return MethodResult::AppError("asset hot reload is not available (editor build only)");

	if(method == "assets.hotReload.status"){
		std::uint64_t since = 0;
		if(params.contains("since")){
			if(!params["since"].is_number_unsigned() && !params["since"].is_number_integer()){
				return MethodResult::InvalidParams("params.since must be a record sequence number");
			}
			since = params["since"].get<std::uint64_t>();
		}
		return MethodResult::Ok(StatusJson(*service, since));
	}
	if(method == "assets.hotReload.set"){
		if(!params.contains("enabled") || !params["enabled"].is_boolean()){
			return MethodResult::InvalidParams("params.enabled must be true or false");
		}
		service->SetEnabled(params["enabled"].get<bool>());
		return MethodResult::Ok(StatusJson(*service, service->GetStatus().lastSeq));
	}
	return MethodResult::Fail(-32601, "unknown method: " + method);
}

} // namespace automation
