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
// params の型は登録した Schema で Engine が検証済み (ISSUE-098)。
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

// ---------------------------------------------------------------------
// assets.* の登録 (ISSUE-098)。Handler は下の DispatchAssetMethod。
// ---------------------------------------------------------------------
constexpr const char* kAssetDefs = R"json({
	"hotReloadStatus": {
		"type": "object",
		"properties": {
			"available": {"type": "boolean", "description": "The hot reload service is initialized"},
			"enabled": {"type": "boolean"},
			"batches": {"type": "integer", "description": "Change batches processed"},
			"reloads": {"type": "integer", "description": "Successful reloads"},
			"failures": {"type": "integer", "description": "Reloads that failed (retries used up, or a compile error)"},
			"pending": {"type": "integer", "description": "Changes queued while disabled"},
			"lastSeq": {"type": "integer", "description": "Newest record sequence number; pass it as the next since"},
			"roots": {"type": "array", "items": {"type": "string"}, "description": "Watched folders"},
			"records": {"type": "array", "items": {"type": "object", "properties": {
				"seq": {"type": "integer"},
				"kind": {"type": "string", "description": "texture / model / material (.mtl) / model-texture / compiled-shader / material-shader / shader / database"},
				"path": {"type": "string"},
				"guid": {"type": "string"},
				"ok": {"type": "boolean"},
				"message": {"type": "string"},
				"ms": {"type": "number", "description": "Reload time in milliseconds"}
			}, "required": ["seq", "kind", "path", "guid", "ok", "message", "ms"]}}
		},
		"required": ["available", "enabled", "batches", "reloads", "failures", "pending", "lastSeq", "roots", "records"]
	}
})json";

#define ASSET_UNAVAILABLE_ERRORS R"json([{"code": -32000, "when": "asset hot reload is not available (editor builds only)"}])json"

const MethodSpec kAssetMethods[] = {
	{ "assets.hotReload.status",
	  "Asset hot reload state and the reload records after since (texture, model, .mtl, shader and asset database changes).",
	  R"json({"properties": {
		"since": {"type": "integer", "minimum": 0, "description": "Return records with seq > since (default 0 = all kept records)"}
	  }})json",
	  R"json({"$ref": "#/$defs/hotReloadStatus"})json",
	  ASSET_UNAVAILABLE_ERRORS },
	{ "assets.hotReload.set",
	  "Turn asset hot reload on or off. Changes made while it is off are applied when it is turned on. "
	  "Hidden / background launches start with it off unless --hot-reload on. Returns the status (no records).",
	  R"json({"properties": {"enabled": {"type": "boolean"}}, "required": ["enabled"]})json",
	  R"json({"$ref": "#/$defs/hotReloadStatus"})json",
	  ASSET_UNAVAILABLE_ERRORS },
};

#undef ASSET_UNAVAILABLE_ERRORS

std::optional<MethodResult> DispatchAssetMethod(const AutomationContext&, const std::string& method, const Json& params){
	if(method.rfind("assets.", 0) != 0) return std::nullopt;
	AssetHotReloadService* service = AssetHotReloadService::Active();
	if(!service) return MethodResult::AppError("asset hot reload is not available (editor build only)");

	if(method == "assets.hotReload.status"){
		return MethodResult::Ok(StatusJson(*service, params.value("since", static_cast<std::uint64_t>(0))));
	}
	if(method == "assets.hotReload.set"){
		service->SetEnabled(params["enabled"].get<bool>());
		return MethodResult::Ok(StatusJson(*service, service->GetStatus().lastSeq));
	}
	return std::nullopt;
}

const MethodGroupRegistration kAssetGroup({ "assets", 50, kAssetMethods, &DispatchAssetMethod, kAssetDefs });

} // namespace

} // namespace automation
