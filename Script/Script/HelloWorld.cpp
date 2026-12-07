#include "HelloWorld.h"
#include "../../Modules/Hello/Include/HelloModuleAPI.h"
//#include "Scene/scene.h"
//#include "Scene/sceneManager.h"
//#include "DebugTools/DebugSystem.h"

void HelloWorld::OnStart() {
	//ref.GetScene()->manager->debug->LOG_INFO((text + std::string("")).c_str());
	int a = 1;
	a = 2;

	// オプトイン Module (ISSUE-104) の使い方の例。sample.hello が Project で有効なときだけ Table が引ける
	// (無効なら nullptr)。戻り値は保持せず、使う度に引き直す。
	if(const HelloScriptAPI* hello = GetModuleTable<HelloScriptAPI>()) {
		char greeting[64] = {};
		hello->greet(text.c_str(), greeting, sizeof(greeting));
		text = greeting;
	}
}
