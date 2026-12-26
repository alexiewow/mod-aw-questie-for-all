#include "Config.h"
#include "Log.h"
#include "ScriptMgr.h"
#if __has_include("WorldScript.h")
#include "WorldScript.h"
#endif

namespace
{
    class AWQuestiePlayerbotsWorld final : public WorldScript
    {
    public:
        AWQuestiePlayerbotsWorld() : WorldScript("AWQuestiePlayerbotsWorld") { }

        void OnAfterConfigLoad(bool reload) override
        {
            bool const enabled = sConfigMgr->GetOption<bool>("AWQuestiePlayerbots.Enabled", false);
            LOG_INFO("module", "AWQuestiePlayerbots QP.1 {} - {} (configuration only)",
                reload ? "reloaded" : "initialised", enabled ? "enabled" : "disabled");
        }
    };
}

void AddAWQuestiePlayerbotsScripts()
{
    new AWQuestiePlayerbotsWorld();
}
