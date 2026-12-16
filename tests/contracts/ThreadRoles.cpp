// Compile-time contract test (clang -verify): which calls -Wthread-safety must flag, and which it must accept.
#include <GWCA/stdlib/GameThreadMgr.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

namespace {
    // Code the game doesn't run: a render callback, WndProc, a worker thread.
    void FromAnyThread()
    {
        GW::Agents::ChangeTarget(GW::AgentID{1}); // expected-warning {{calling function 'ChangeTarget' requires holding role 'game_thread' exclusively}}
        GW::Agents::ChangeTarget(static_cast<const GW::Agent*>(nullptr)); // expected-warning {{calling function 'ChangeTarget' requires holding role 'game_thread' exclusively}}
        GW::Chat::SendChat('#', L"hi"); // expected-warning {{calling function 'SendChat' requires holding role 'game_thread' exclusively}}
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendDialog); // expected-warning {{calling function 'SendUIMessage' requires holding role 'game_thread' exclusively}}

        // These move themselves onto the game thread, in the closed GWCA and in gwca_open alike.
        GW::UI::SetPreference(GW::UI::FlagPreference::ShowChatTimestamps, true);
        GW::Chat::WriteChat(GW::Chat::Channel::CHANNEL_GWCA1, L"hi");

        // Deferring is the fix; a lambda says where it runs.
        GW::GameThread::Enqueue([] {
            GW::Agents::ChangeTarget(GW::AgentID{1}); // expected-warning {{calling function 'ChangeTarget' requires holding role 'game_thread' exclusively}}
        });
        GW::GameThread::Enqueue([]() GWCA_SAFE_POINT {
            GW::Agents::ChangeTarget(GW::AgentID{1});
        });
        GW::GameThread::Enqueue([] {
            GW::GameThread::AssertOnGameThread();
            GW::Agents::ChangeTarget(GW::AgentID{1});
        });
    }

    // A game-thread callback, or a helper only called from one.
    GWCA_GAME_THREAD void OnGameThread()
    {
        GW::Agents::ChangeTarget(GW::AgentID{1});
        GW::SkillbarMgr::UseSkill(0);
    }

    // Must not run inside the game's own dispatch, e.g. because it rebuilds the frame being dispatched to.
    GWCA_SAFE_POINT void RebuildDialog() {}

    // UI message and packet callbacks run on the game thread, but inside the game's dispatch.
    GWCA_GAME_THREAD void OnUIMessage()
    {
        OnGameThread();
        RebuildDialog(); // expected-warning {{calling function 'RebuildDialog' requires holding role 'safe_point' exclusively}}
        GW::GameThread::Enqueue([]() GWCA_SAFE_POINT { RebuildDialog(); });
    }

    GWCA_SAFE_POINT void OnFrame()
    {
        OnGameThread();
        RebuildDialog();
    }

    void FromWndProc()
    {
        OnGameThread(); // expected-warning {{calling function 'OnGameThread' requires holding role 'game_thread' exclusively}}
    }
}

int main()
{
    FromAnyThread();
    FromWndProc();
    return 0;
}
