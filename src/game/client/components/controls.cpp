/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include <base/math.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <game/client/components/camera.h>
#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/components/scoreboard.h>
#include <game/client/gameclient.h>
#include <game/collision.h>

#include <vector>  
#include <cstring>
#include <base/vmath.h>

#include "controls.h"

CControls::CControls()
{
	mem_zero(&m_aLastData, sizeof(m_aLastData));
	mem_zero(m_aMousePos, sizeof(m_aMousePos));
	mem_zero(m_aMousePosOnAction, sizeof(m_aMousePosOnAction));
	mem_zero(m_aTargetPos, sizeof(m_aTargetPos));
	m_AutoRightEnd = 0;  
	m_AutoLeftEnd = 0;
	m_AutoHookEnd = 0;
	m_bRecording = false;  
	m_bReplaying = false;  
	m_RecordTargetId = -1;  
	m_ReplayIndex = 0;
}

void CControls::OnReset()
{
	ResetInput(0);
	ResetInput(1);

	for(int &AmmoCount : m_aAmmoCount)
		AmmoCount = 0;

	m_LastSendTime = 0;
}

void CControls::ResetInput(int Dummy)
{
	m_aLastData[Dummy].m_Direction = 0;
	// simulate releasing the fire button
	if((m_aLastData[Dummy].m_Fire & 1) != 0)
		m_aLastData[Dummy].m_Fire++;
	m_aLastData[Dummy].m_Fire &= INPUT_STATE_MASK;
	m_aLastData[Dummy].m_Jump = 0;
	m_aInputData[Dummy] = m_aLastData[Dummy];

	m_aInputDirectionLeft[Dummy] = 0;
	m_aInputDirectionRight[Dummy] = 0;
}

void CControls::OnPlayerDeath()
{
	for(int &AmmoCount : m_aAmmoCount)
		AmmoCount = 0;
}

struct CInputState
{
	CControls *m_pControls;
	int *m_apVariables[NUM_DUMMIES];
};

void CControls::ConKeyInputState(IConsole::IResult *pResult, void *pUserData)
{
	CInputState *pState = (CInputState *)pUserData;

	if(pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active)
		return;

	*pState->m_apVariables[g_Config.m_ClDummy] = pResult->GetInteger(0);
}

void CControls::ConKeyInputCounter(IConsole::IResult *pResult, void *pUserData)
{
	CInputState *pState = (CInputState *)pUserData;

	if((pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active) || pState->m_pControls->GameClient()->m_Spectator.IsActive())
		return;

	int *pVariable = pState->m_apVariables[g_Config.m_ClDummy];
	if(((*pVariable) & 1) != pResult->GetInteger(0))
		(*pVariable)++;
	*pVariable &= INPUT_STATE_MASK;
}

struct CInputSet
{
	CControls *m_pControls;
	int *m_apVariables[NUM_DUMMIES];
	int m_Value;
};

void CControls::ConKeyInputSet(IConsole::IResult *pResult, void *pUserData)
{
	CInputSet *pSet = (CInputSet *)pUserData;
	if(pResult->GetInteger(0))
	{
		*pSet->m_apVariables[g_Config.m_ClDummy] = pSet->m_Value;
	}
}

void CControls::ConKeyInputNextPrevWeapon(IConsole::IResult *pResult, void *pUserData)
{
	CInputSet *pSet = (CInputSet *)pUserData;
	ConKeyInputCounter(pResult, pSet);
	pSet->m_pControls->m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = 0;
}

void CControls::ConAutoRight(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    float Seconds = pResult->GetFloat(0);  
    pSelf->m_AutoRightEnd = time_get() + (int64_t)(Seconds * time_freq());  
    pSelf->m_AutoLeftEnd = 0; // 取消 left 方向  
}  
  
void CControls::ConAutoLeft(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    float Seconds = pResult->GetFloat(0);  
    pSelf->m_AutoLeftEnd = time_get() + (int64_t)(Seconds * time_freq());  
    pSelf->m_AutoRightEnd = 0; // 取消 right 方向  
}
  
void CControls::ConAutoJump(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    // 直接设置跳跃为1，SnapInput会在下一帧发送后自动清零（或你可以手动清零）  
    pSelf->m_aInputData[g_Config.m_ClDummy].m_Jump = 1;  
}

void CControls::ConAutoSwitch(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    int WeaponId = pResult->GetInteger(0);  
    pSelf->m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = WeaponId;  
}

void CControls::ConAutoFire(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    int *pFire = &pSelf->m_aInputData[g_Config.m_ClDummy].m_Fire;  
    // 确保当前为偶数（松开状态），然后 +1 触发开火  
    if((*pFire & 1) == 0)  
        (*pFire)++;  
    *pFire &= INPUT_STATE_MASK;  
}

void CControls::ConAutoHook(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    float Seconds = pResult->GetFloat(0);  
    pSelf->m_AutoHookEnd = time_get() + (int64_t)(Seconds * time_freq());  
}

void CControls::ConIf(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    float Seconds = pResult->GetFloat(0);  
    const char *pCondition = pResult->GetString(1);  
    const char *pCommand = pResult->GetString(2);  
    // 第四个参数可选，不传则默认 1 次，传 -1 则无限  
    int MaxTriggers = pResult->NumArguments() >= 4 ? pResult->GetInteger(3) : 1;  
  
    SConditionalCmd Cmd;  
    Cmd.m_EndTime = time_get() + (int64_t)(Seconds * time_freq());  
    Cmd.m_MaxTriggers = MaxTriggers;  
    str_copy(Cmd.m_aCondition, pCondition, sizeof(Cmd.m_aCondition));  
    str_copy(Cmd.m_aCommand, pCommand, sizeof(Cmd.m_aCommand));  
    pSelf->m_vConditionalCmds.push_back(Cmd);  
}

void CControls::ConFor(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    int Count = pResult->GetInteger(0);  
    const char *pCmd = pResult->GetString(1);  
  
    // 清空已有的 for 队列，新指令顶掉旧指令  
    pSelf->m_vDeferredCmds.clear();  
  
    if(Count <= 0)  
        return;  
  
    SDeferredCmd Cmd;  
    Cmd.m_Count = Count;  
    str_copy(Cmd.m_aCommand, pCmd, sizeof(Cmd.m_aCommand));  
    pSelf->m_vDeferredCmds.push_back(Cmd);  
}

void CControls::ConCancelIf(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    pSelf->m_vConditionalCmds.clear();  
}

void CControls::ConWhile(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    int Count = pResult->NumArguments();  
    for(int i = 0; i < Count; i++)  
    {  
        const char *pCmd = pResult->GetString(i);  
        if(pCmd && pCmd[0] != '\0')  
            pSelf->Console()->ExecuteLine(pCmd);  
    }  
}

void CControls::ConMvrcd(IConsole::IResult *pResult, void *pUserData)
{
	CControls *pSelf = (CControls *)pUserData;
	const char *pName = pResult->GetString(0);

	pSelf->m_bRecording = false;
	pSelf->m_bReplaying = false;

	int TargetId = -1;
	int LocalId = pSelf->GameClient()->m_Snap.m_LocalClientId;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(i == LocalId)
			continue;
		if(!pSelf->GameClient()->m_Snap.m_aCharacters[i].m_Active)
			continue;
		if(str_comp(pSelf->GameClient()->m_aClients[i].m_aName, pName) == 0)
		{
			TargetId = i;
			break;
		}
	}

	if(TargetId == -1)
	{
		pSelf->GameClient()->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mvrcd", "Player not found");
		return;
	}

	pSelf->m_vRecordedFrames.clear();
	pSelf->m_RecordTargetId = TargetId;
	pSelf->m_bRecording = true;
	// ← 不在这里读 m_PreInput，在 SnapInput() 每帧读
}
  
void CControls::ConStop(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    if(pSelf->m_bRecording)  
    {  
        pSelf->m_bRecording = false;  
        char aBuf[64];  
        str_format(aBuf, sizeof(aBuf), "Recording stopped. %d frames recorded.",  
            (int)pSelf->m_vRecordedFrames.size());  
        pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "stop", aBuf);  
    }  
    else if(pSelf->m_bReplaying)  
    {  
        pSelf->m_bReplaying = false;  
        pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "stop", "Replay stopped");  
    }  
    else  
    {  
        pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "stop",  
            "Not recording or replaying");  
    }  
}
  
void CControls::ConRedo(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    if(pSelf->m_vRecordedFrames.empty())  
    {  
        pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "redo",  
            "No recorded frames to replay");  
        return;  
    }  
    pSelf->m_bRecording = false;  
    pSelf->m_bReplaying = true;  
    pSelf->m_ReplayIndex = 0;  
    pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "redo", "Replay started");  
}

void CControls::OnConsoleInit()
{
	// game commands
	{
		static CInputState s_State = {this, {&m_aInputDirectionLeft[0], &m_aInputDirectionLeft[1]}};
		Console()->Register("+left", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Move left");
	}
	{
		static CInputState s_State = {this, {&m_aInputDirectionRight[0], &m_aInputDirectionRight[1]}};
		Console()->Register("+right", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Move right");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Jump, &m_aInputData[1].m_Jump}};
		Console()->Register("+jump", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Jump");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Hook, &m_aInputData[1].m_Hook}};
		Console()->Register("+hook", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Hook");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Fire, &m_aInputData[1].m_Fire}};
		Console()->Register("+fire", "", CFGFLAG_CLIENT, ConKeyInputCounter, &s_State, "Fire");
	}
	{
		static CInputState s_State = {this, {&m_aShowHookColl[0], &m_aShowHookColl[1]}};
		Console()->Register("+showhookcoll", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Show Hook Collision");
	}

	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 1};
		Console()->Register("+weapon1", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to hammer");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 2};
		Console()->Register("+weapon2", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to gun");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 3};
		Console()->Register("+weapon3", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to shotgun");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 4};
		Console()->Register("+weapon4", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to grenade");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 5};
		Console()->Register("+weapon5", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to laser");
	}

	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_NextWeapon, &m_aInputData[1].m_NextWeapon}, 0};
		Console()->Register("+nextweapon", "", CFGFLAG_CLIENT, ConKeyInputNextPrevWeapon, &s_Set, "Switch to next weapon");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_PrevWeapon, &m_aInputData[1].m_PrevWeapon}, 0};
		Console()->Register("+prevweapon", "", CFGFLAG_CLIENT, ConKeyInputNextPrevWeapon, &s_Set, "Switch to previous weapon");
	}
	{  
        Console()->Register("aim_angle", "f[angle in degrees]", CFGFLAG_CLIENT, ConSetAimAngle, this, "Set aim angle in degrees");  
		Console()->Register("right", "f[seconds]", CFGFLAG_CLIENT, ConAutoRight, this, "Move right for N seconds");  
		Console()->Register("left",  "f[seconds]", CFGFLAG_CLIENT, ConAutoLeft,  this, "Move left for N seconds");  
		Console()->Register("jump",  "",           CFGFLAG_CLIENT, ConAutoJump,  this, "Jump once");
		Console()->Register("switch", "i[weapon_id]", CFGFLAG_CLIENT, ConAutoSwitch, this, "Switch to weapon (1=hammer,2=gun,3=shotgun,4=grenade,5=laser)");  
		Console()->Register("fire",   "",             CFGFLAG_CLIENT, ConAutoFire,   this, "Fire once");  
		Console()->Register("hook", "f[seconds]", CFGFLAG_CLIENT, ConAutoHook, this, "Hook for N seconds");
		Console()->Register("if", "f[seconds] s[condition] s[command] ?i[count]", CFGFLAG_CLIENT, ConIf, this,  
			"Execute command up to N times if condition is met within seconds (default count=1, -1=unlimited)");
		Console()->Register("for", "i[count] r[command]", CFGFLAG_CLIENT, ConFor, this,  
    		"Execute command N times, once per frame");
		Console()->Register("cancel_if", "", CFGFLAG_CLIENT, ConCancelIf, this,  
    		"Cancel all pending if conditions");
		Console()->Register("while", "s[cmd1] ?s[cmd2] ?s[cmd3] ?s[cmd4] ?s[cmd5] ?s[cmd6] ?s[cmd7] ?s[cmd8]", CFGFLAG_CLIENT, ConWhile, this,  
    		"Execute multiple commands simultaneously");
		Console()->Register("getplayer", "s[action]", CFGFLAG_CLIENT, ConGetPlayer, this,  
    		"Get nearest player info: 'skin' to copy skin, 'aim' to aim at them");
		Console()->Register("mvrcd", "s[nickname]", CFGFLAG_CLIENT, ConMvrcd, this,  
    		"Record a nearby player's input by exact nickname");  
		Console()->Register("stop", "", CFGFLAG_CLIENT, ConStop, this,  
			"Stop recording or replaying");  
		Console()->Register("redo", "", CFGFLAG_CLIENT, ConRedo, this,  
			"Replay the last recorded input");
    } 

}

void CControls::OnMessage(int Msg, void *pRawMsg)
{
	if(Msg == NETMSGTYPE_SV_WEAPONPICKUP)
	{
		CNetMsg_Sv_WeaponPickup *pMsg = (CNetMsg_Sv_WeaponPickup *)pRawMsg;
		if(g_Config.m_ClAutoswitchWeapons)
			m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = pMsg->m_Weapon + 1;
		// We don't really know ammo count, until we'll switch to that weapon, but any non-zero count will suffice here
		m_aAmmoCount[maximum(0, pMsg->m_Weapon % NUM_WEAPONS)] = 10;
	}
}

int CControls::SnapInput(int *pData)  
{  
    // update player state  
    if(GameClient()->m_Chat.IsActive())  
        m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_CHATTING;  
    else if(GameClient()->m_Menus.IsActive())  
        m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_IN_MENU;  
    else  
        m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_PLAYING;  
  
    if(GameClient()->m_Scoreboard.IsActive())  
        m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_SCOREBOARD;  
  
    if(Client()->ServerCapAnyPlayerFlag() && GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy])  
        m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_AIM;  
  
    if(Client()->ServerCapAnyPlayerFlag() && GameClient()->m_Camera.CamType() == CCamera::CAMTYPE_SPEC)  
        m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_SPEC_CAM;  
  
    bool Send = m_aLastData[g_Config.m_ClDummy].m_PlayerFlags != m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;  
    m_aLastData[g_Config.m_ClDummy].m_PlayerFlags = m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;  
  
    // we freeze the input if chat or menu is activated  
    if(!(m_aInputData[g_Config.m_ClDummy].m_PlayerFlags & PLAYERFLAG_PLAYING))  
    {  
        if(!GameClient()->m_GameInfo.m_BugDDRaceInput)  
            ResetInput(g_Config.m_ClDummy);  
  
        mem_copy(pData, &m_aInputData[g_Config.m_ClDummy], sizeof(m_aInputData[0]));  
  
        m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)m_aMousePos[g_Config.m_ClDummy].x;  
        m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)m_aMousePos[g_Config.m_ClDummy].y;  
  
        Send = Send || time_get() > m_LastSendTime + time_freq();  
    }  
    else  
    {  
        // ↓ 非回放时使用鼠标，回放时由回放块覆盖 TargetX/Y  
        if(!m_bReplaying)  
        {  
            m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)m_aMousePos[g_Config.m_ClDummy].x;  
            m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)m_aMousePos[g_Config.m_ClDummy].y;  
  
            if(g_Config.m_ClSubTickAiming && m_aMousePosOnAction[g_Config.m_ClDummy] != vec2(0.0f, 0.0f))  
            {  
                m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)m_aMousePosOnAction[g_Config.m_ClDummy].x;  
                m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)m_aMousePosOnAction[g_Config.m_ClDummy].y;  
                m_aMousePosOnAction[g_Config.m_ClDummy] = vec2(0.0f, 0.0f);  
            }  
  
            if(!m_aInputData[g_Config.m_ClDummy].m_TargetX && !m_aInputData[g_Config.m_ClDummy].m_TargetY)  
            {  
                m_aInputData[g_Config.m_ClDummy].m_TargetX = 1;  
                m_aMousePos[g_Config.m_ClDummy].x = 1;  
            }  
        }  
  
        // set direction  
        m_aInputData[g_Config.m_ClDummy].m_Direction = 0;  
        if(m_aInputDirectionLeft[g_Config.m_ClDummy] && !m_aInputDirectionRight[g_Config.m_ClDummy])  
            m_aInputData[g_Config.m_ClDummy].m_Direction = -1;  
        if(!m_aInputDirectionLeft[g_Config.m_ClDummy] && m_aInputDirectionRight[g_Config.m_ClDummy])  
            m_aInputData[g_Config.m_ClDummy].m_Direction = 1;  
  
        // auto right/left（在回放块之前，会被回放块的 m_Direction 覆盖）  
        int64_t Now = time_get();  
        if(Now < m_AutoRightEnd)  
        {  
            m_aInputData[g_Config.m_ClDummy].m_Direction = 1;  
        }  
        if(Now < m_AutoLeftEnd)  
        {  
            m_aInputData[g_Config.m_ClDummy].m_Direction = -1;  
        }  
  
        // auto hook（回放时跳过，防止覆盖回放中的 m_Hook）  
        if(!m_bReplaying)  
        {  
            if(Now < m_AutoHookEnd)  
                m_aInputData[g_Config.m_ClDummy].m_Hook = 1;  
            else  
                m_aInputData[g_Config.m_ClDummy].m_Hook = 0;  
        }  
  
        // auto jump（单次跳跃，由回放块或 ConAutoJump 设置）  
        // 注意：m_Jump 的清零在末尾发送后处理，这里不设置  
  
        // ===== 录制逻辑 =====  
// 录制块：必须在 Send 判断之前，与 m_bReplaying 互斥  
		if(m_bRecording && m_RecordTargetId >= 0)  
		{  
			int Tick = Client()->GameTick(g_Config.m_ClDummy);  
			dbg_msg("mvrcd", "recording block reached, tick=%d target=%d", Tick, m_RecordTargetId);  
		
			const CNetMsg_Sv_PreInput PreInput = GameClient()->m_aClients[m_RecordTargetId].m_aPreInputs[Tick % 200];  
			dbg_msg("mvrcd", "preinput IntendedTick=%d, Tick=%d", PreInput.m_IntendedTick, Tick);  
		
			if(PreInput.m_IntendedTick == Tick)  
			{  
				// 有新输入，录制当前帧  
				SRecordedFrame Frame;  
				Frame.m_Direction    = PreInput.m_Direction;  
				Frame.m_TargetX      = PreInput.m_TargetX;  
				Frame.m_TargetY      = PreInput.m_TargetY;  
				Frame.m_Jump         = PreInput.m_Jump;  
				Frame.m_Fire         = PreInput.m_Fire;  
				Frame.m_Hook         = PreInput.m_Hook;  
				Frame.m_WantedWeapon = PreInput.m_WantedWeapon;  
				Frame.m_NextWeapon   = PreInput.m_NextWeapon;  
				Frame.m_PrevWeapon   = PreInput.m_PrevWeapon;  
				m_vRecordedFrames.push_back(Frame);  
				dbg_msg("mvrcd", "new frame recorded, total=%d", (int)m_vRecordedFrames.size());  
			}  
			else if(!m_vRecordedFrames.empty())  
			{  
				// 输入未变化（服务端去重未发送），复用上一帧  
				m_vRecordedFrames.push_back(m_vRecordedFrames.back());  
				dbg_msg("mvrcd", "reused last frame, total=%d", (int)m_vRecordedFrames.size());  
			}  
			// 如果队列为空且还没收到第一帧有效数据，跳过（等待）  
		}
		
        // ===== 回放逻辑 =====  
        if(m_bReplaying)  
        {  
            if(m_ReplayIndex >= (int)m_vRecordedFrames.size())  
            {  
                // 回放结束  
                m_bReplaying = false;  
                Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "redo",  
                    "Replay finished");  
            }  
            else  
            {  
                const SRecordedFrame &Frame = m_vRecordedFrames[m_ReplayIndex];  
  
                m_aInputData[g_Config.m_ClDummy].m_Direction    = Frame.m_Direction;  
                m_aInputData[g_Config.m_ClDummy].m_TargetX      = Frame.m_TargetX;  
                m_aInputData[g_Config.m_ClDummy].m_TargetY      = Frame.m_TargetY;  
                m_aInputData[g_Config.m_ClDummy].m_Jump         = Frame.m_Jump;  
                m_aInputData[g_Config.m_ClDummy].m_Hook         = Frame.m_Hook;  
                m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = Frame.m_WantedWeapon;  
                m_aInputData[g_Config.m_ClDummy].m_NextWeapon   = Frame.m_NextWeapon;  
                m_aInputData[g_Config.m_ClDummy].m_PrevWeapon   = Frame.m_PrevWeapon;  
  
                // Fire 奇偶计数器机制，不能直接赋值  
                int *pFire = &m_aInputData[g_Config.m_ClDummy].m_Fire;  
                bool ReplayFireOn = (Frame.m_Fire & 1) != 0;  
                bool CurFireOn    = (*pFire & 1) != 0;  
                if(ReplayFireOn != CurFireOn)  
                {  
                    (*pFire)++;  
                    *pFire &= INPUT_STATE_MASK;  
                }  
  
                m_ReplayIndex++;  
                Send = true; // 强制发送，确保回放输入被服务器接收  
            }  
        }  
  
        // ===== for 队列处理 =====  
        for(int i = (int)m_vDeferredCmds.size() - 1; i >= 0; i--)  
        {  
            SDeferredCmd &Cmd = m_vDeferredCmds[i];  
            Console()->ExecuteLine(Cmd.m_aCommand);  
            Cmd.m_Count--;  
            if(Cmd.m_Count <= 0)  
                m_vDeferredCmds.erase(m_vDeferredCmds.begin() + i);  
        }  
  
        // ===== if 条件队列处理 =====  
        for(int i = (int)m_vConditionalCmds.size() - 1; i >= 0; i--)  
        {  
            SConditionalCmd &Cmd = m_vConditionalCmds[i];  
            if(Now > Cmd.m_EndTime)  
            {  
                m_vConditionalCmds.erase(m_vConditionalCmds.begin() + i);  
                continue;  
            }  
            if(CheckCondition(Cmd.m_aCondition))  
            {  
                Console()->ExecuteLine(Cmd.m_aCommand);  
                if(Cmd.m_MaxTriggers > 0)  
                {  
                    Cmd.m_MaxTriggers--;  
                    if(Cmd.m_MaxTriggers == 0)  
                        m_vConditionalCmds.erase(m_vConditionalCmds.begin() + i);  
                }  
                // m_MaxTriggers == -1 时无限触发，不移除  
            }  
        }  
  
        // dummy copy moves（原始逻辑保持不变）  
        if(g_Config.m_ClDummyCopyMoves)  
        {  
            CNetObj_PlayerInput *pDummyInput = &GameClient()->m_DummyInput;  
            pDummyInput->m_Direction = m_aInputData[g_Config.m_ClDummy].m_Direction;  
            pDummyInput->m_Hook = m_aInputData[g_Config.m_ClDummy].m_Hook;  
            pDummyInput->m_Jump = m_aInputData[g_Config.m_ClDummy].m_Jump;  
            pDummyInput->m_PlayerFlags = m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;  
            pDummyInput->m_TargetX = m_aInputData[g_Config.m_ClDummy].m_TargetX;  
            pDummyInput->m_TargetY = m_aInputData[g_Config.m_ClDummy].m_TargetY;  
            pDummyInput->m_WantedWeapon = m_aInputData[g_Config.m_ClDummy].m_WantedWeapon;  
  
            if(!g_Config.m_ClDummyControl)  
                pDummyInput->m_Fire += m_aInputData[g_Config.m_ClDummy].m_Fire - m_aLastData[g_Config.m_ClDummy].m_Fire;  
  
            pDummyInput->m_NextWeapon += m_aInputData[g_Config.m_ClDummy].m_NextWeapon - m_aLastData[g_Config.m_ClDummy].m_NextWeapon;  
            pDummyInput->m_PrevWeapon += m_aInputData[g_Config.m_ClDummy].m_PrevWeapon - m_aLastData[g_Config.m_ClDummy].m_PrevWeapon;  
  
            m_aInputData[!g_Config.m_ClDummy] = *pDummyInput;  
        }  
  
        if(g_Config.m_ClDummyControl)  
        {  
            CNetObj_PlayerInput *pDummyInput = &GameClient()->m_DummyInput;  
            pDummyInput->m_Jump = g_Config.m_ClDummyJump;  
  
            if(g_Config.m_ClDummyFire)  
                pDummyInput->m_Fire = g_Config.m_ClDummyFire;  
            else if((pDummyInput->m_Fire & 1) != 0)  
                pDummyInput->m_Fire++;  
  
            pDummyInput->m_Hook = g_Config.m_ClDummyHook;  
        }  
  #ifdef CONF_DEBUG  
        if(g_Config.m_DbgStress)  
        {  
            float t = Client()->LocalTime();  
            mem_zero(&m_aInputData[g_Config.m_ClDummy], sizeof(m_aInputData[0]));  
  
            m_aInputData[g_Config.m_ClDummy].m_Direction = ((int)t / 2) & 1;  
            m_aInputData[g_Config.m_ClDummy].m_Jump = ((int)t);  
            m_aInputData[g_Config.m_ClDummy].m_Fire = ((int)(t * 10));  
            m_aInputData[g_Config.m_ClDummy].m_Hook = ((int)(t * 2)) & 1;  
            m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = ((int)t) % NUM_WEAPONS;  
            m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)(std::sin(t * 3) * 100.0f);  
            m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)(std::cos(t * 3) * 100.0f);  
        }  
#endif  
        // check if we need to send input  
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Direction != m_aLastData[g_Config.m_ClDummy].m_Direction;  
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Jump != m_aLastData[g_Config.m_ClDummy].m_Jump;  
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Fire != m_aLastData[g_Config.m_ClDummy].m_Fire;  
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Hook != m_aLastData[g_Config.m_ClDummy].m_Hook;  
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_WantedWeapon != m_aLastData[g_Config.m_ClDummy].m_WantedWeapon;  
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_NextWeapon != m_aLastData[g_Config.m_ClDummy].m_NextWeapon;  
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_PrevWeapon != m_aLastData[g_Config.m_ClDummy].m_PrevWeapon;  
        Send = Send || time_get() > m_LastSendTime + time_freq() / 25; // send at least 25 Hz  
        Send = Send || (GameClient()->m_Snap.m_pLocalCharacter && GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_NINJA && (m_aInputData[g_Config.m_ClDummy].m_Direction || m_aInputData[g_Config.m_ClDummy].m_Jump || m_aInputData[g_Config.m_ClDummy].m_Hook));  
  
        // 回放时强制发送  
        if(m_bReplaying)  
            Send = true;  
    }  
  
    // copy and return size  
    m_aLastData[g_Config.m_ClDummy] = m_aInputData[g_Config.m_ClDummy];  
  
    if(!Send)  
        return 0;  
  
    m_LastSendTime = time_get();  
    mem_copy(pData, &m_aInputData[g_Config.m_ClDummy], sizeof(m_aInputData[0]));  
  
    // 仅在非回放模式下清零，防止卡跳/卡火  
    if(!m_bReplaying)  
    {  
        m_aInputData[g_Config.m_ClDummy].m_Jump = 0;  
        int *pFire = &m_aInputData[g_Config.m_ClDummy].m_Fire;  
        if((*pFire & 1) != 0)  
        {  
            (*pFire)++;  
            *pFire &= INPUT_STATE_MASK;  
        }  
    }  
  
    return sizeof(m_aInputData[0]);  
}

void CControls::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(g_Config.m_ClAutoswitchWeaponsOutOfAmmo && !GameClient()->m_GameInfo.m_UnlimitedAmmo && GameClient()->m_Snap.m_pLocalCharacter)
	{
		// Keep track of ammo count, we know weapon ammo only when we switch to that weapon, this is tracked on server and protocol does not track that
		m_aAmmoCount[maximum(0, GameClient()->m_Snap.m_pLocalCharacter->m_Weapon % NUM_WEAPONS)] = GameClient()->m_Snap.m_pLocalCharacter->m_AmmoCount;
		// Autoswitch weapon if we're out of ammo
		if(m_aInputData[g_Config.m_ClDummy].m_Fire % 2 != 0 &&
			GameClient()->m_Snap.m_pLocalCharacter->m_AmmoCount == 0 &&
			GameClient()->m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_HAMMER &&
			GameClient()->m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_NINJA)
		{
			int Weapon;
			for(Weapon = WEAPON_LASER; Weapon > WEAPON_GUN; Weapon--)
			{
				if(Weapon == GameClient()->m_Snap.m_pLocalCharacter->m_Weapon)
					continue;
				if(m_aAmmoCount[Weapon] > 0)
					break;
			}
			if(Weapon != GameClient()->m_Snap.m_pLocalCharacter->m_Weapon)
				m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = Weapon + 1;
		}
	}

	// update target pos
	if(GameClient()->m_Snap.m_pGameInfoObj && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		// make sure to compensate for smooth dyncam to ensure the cursor stays still in world space if zoomed
		vec2 DyncamOffsetDelta = GameClient()->m_Camera.m_DyncamTargetCameraOffset - GameClient()->m_Camera.m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy];
		float Zoom = GameClient()->m_Camera.m_Zoom;
		m_aTargetPos[g_Config.m_ClDummy] = GameClient()->m_LocalCharacterPos + m_aMousePos[g_Config.m_ClDummy] - DyncamOffsetDelta + DyncamOffsetDelta / Zoom;
	}
	else if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_UsePosition)
	{
		m_aTargetPos[g_Config.m_ClDummy] = GameClient()->m_Snap.m_SpecInfo.m_Position + m_aMousePos[g_Config.m_ClDummy];
	}
	else
	{
		m_aTargetPos[g_Config.m_ClDummy] = m_aMousePos[g_Config.m_ClDummy];
	}
}

bool CControls::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(GameClient()->m_Snap.m_pGameInfoObj && (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
		return false;

	if(CursorType == IInput::CURSOR_JOYSTICK && g_Config.m_InpControllerAbsolute && GameClient()->m_Snap.m_pGameInfoObj && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		vec2 AbsoluteDirection;
		if(Input()->GetActiveJoystick()->Absolute(&AbsoluteDirection.x, &AbsoluteDirection.y))
			m_aMousePos[g_Config.m_ClDummy] = AbsoluteDirection * GetMaxMouseDistance();
		return true;
	}

	float Factor = 1.0f;
	if(g_Config.m_ClDyncam && g_Config.m_ClDyncamMousesens)
	{
		Factor = g_Config.m_ClDyncamMousesens / 100.0f;
	}
	else
	{
		switch(CursorType)
		{
		case IInput::CURSOR_MOUSE:
			Factor = g_Config.m_InpMousesens / 100.0f;
			break;
		case IInput::CURSOR_JOYSTICK:
			Factor = g_Config.m_InpControllerSens / 100.0f;
			break;
		default:
			dbg_msg("assert", "CControls::OnCursorMove CursorType %d", (int)CursorType);
			dbg_break();
			break;
		}
	}

	if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0)
		Factor *= GameClient()->m_Camera.m_Zoom;

	m_aMousePos[g_Config.m_ClDummy] += vec2(x, y) * Factor;
	ClampMousePos();
	return true;
}

void CControls::ClampMousePos()
{
	if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0)
	{
		m_aMousePos[g_Config.m_ClDummy].x = std::clamp(m_aMousePos[g_Config.m_ClDummy].x, -201.0f * 32, (Collision()->GetWidth() + 201.0f) * 32.0f);
		m_aMousePos[g_Config.m_ClDummy].y = std::clamp(m_aMousePos[g_Config.m_ClDummy].y, -201.0f * 32, (Collision()->GetHeight() + 201.0f) * 32.0f);
	}
	else
	{
		const float MouseMin = GetMinMouseDistance();
		const float MouseMax = GetMaxMouseDistance();

		float MouseDistance = length(m_aMousePos[g_Config.m_ClDummy]);
		if(MouseDistance < 0.001f)
		{
			m_aMousePos[g_Config.m_ClDummy].x = 0.001f;
			m_aMousePos[g_Config.m_ClDummy].y = 0;
			MouseDistance = 0.001f;
		}
		if(MouseDistance < MouseMin)
			m_aMousePos[g_Config.m_ClDummy] = normalize_pre_length(m_aMousePos[g_Config.m_ClDummy], MouseDistance) * MouseMin;
		MouseDistance = length(m_aMousePos[g_Config.m_ClDummy]);
		if(MouseDistance > MouseMax)
			m_aMousePos[g_Config.m_ClDummy] = normalize_pre_length(m_aMousePos[g_Config.m_ClDummy], MouseDistance) * MouseMax;
	}
}

float CControls::GetMinMouseDistance() const
{
	return g_Config.m_ClDyncam ? g_Config.m_ClDyncamMinDistance : g_Config.m_ClMouseMinDistance;
}

float CControls::GetMaxMouseDistance() const
{
	float CameraMaxDistance = 200.0f;
	float FollowFactor = (g_Config.m_ClDyncam ? g_Config.m_ClDyncamFollowFactor : g_Config.m_ClMouseFollowfactor) / 100.0f;
	float DeadZone = g_Config.m_ClDyncam ? g_Config.m_ClDyncamDeadzone : g_Config.m_ClMouseDeadzone;
	float MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
	return minimum((FollowFactor != 0 ? CameraMaxDistance / FollowFactor + DeadZone : MaxDistance), MaxDistance);
}

void CControls::ConSetAimAngle(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pControls = (CControls *)pUserData;  
    if(pResult->NumArguments() == 1)  
    {  
        float Angle = pResult->GetFloat(0) * pi / 180.0f;  
        float Distance = 50000.0f;  
          
        // 计算浮点坐标  
        float TargetX = cos(Angle) * Distance;  
        float TargetY = sin(Angle) * Distance;  
          
        // 模拟SnapInput中的整数转换，确保与手动控制一致  
        int IntTargetX = (int)TargetX;  
        int IntTargetY = (int)TargetY;  
          
        // 设置鼠标位置  
        pControls->m_aMousePos[g_Config.m_ClDummy].x = (float)IntTargetX;  
        pControls->m_aMousePos[g_Config.m_ClDummy].y = (float)IntTargetY;  
    }  
}

bool CControls::CheckCondition(const char *pCondition)  
{  
    int LocalId = GameClient()->m_Snap.m_LocalClientId;  
    if(LocalId < 0)  
        return false;  
  
    const CGameClient::CSnapState::CCharacterInfo &CharInfo = GameClient()->m_Snap.m_aCharacters[LocalId];  
    const CGameClient::CClientData &ClientData = GameClient()->m_aClients[LocalId];  
  
    // ── 始终触发（测试用）──  
    if(str_comp(pCondition, "always") == 0)  
        return true;  
  
    // ── 来自 CNetObj_Character 的条件 ──  
    if(!CharInfo.m_Active)  
        return false;  
  
    const CNetObj_Character &Cur = CharInfo.m_Cur;  
  
    // 着地：m_Jumped 为 0 表示没有跳起来  
	if(str_comp(pCondition, "grounded") == 0)  
	{  
		const CNetObj_Character &Cur = CharInfo.m_Cur;  
		float Radius = CCharacterCore::PhysicalSize() / 2;  
		bool IsGrounded = GameClient()->Collision()->CheckPoint(Cur.m_X + Radius, Cur.m_Y + Radius + 5) ||  
						GameClient()->Collision()->CheckPoint(Cur.m_X - Radius, Cur.m_Y + Radius + 5);  
		return IsGrounded;  
	}
    // 在空中  
	if(str_comp(pCondition, "in_air") == 0)  
	{  
		float Radius = CCharacterCore::PhysicalSize() / 2;  
		bool IsGrounded = GameClient()->Collision()->CheckPoint(Cur.m_X + Radius, Cur.m_Y + Radius + 5) ||  
						GameClient()->Collision()->CheckPoint(Cur.m_X - Radius, Cur.m_Y + Radius + 5);  
		return !IsGrounded;  
	}
  
    // 钩子已发出（HookState != HOOK_IDLE，HOOK_IDLE = -1）  
    if(str_comp(pCondition, "hooked") == 0)  
        return Cur.m_HookState != -1;  
  
    // 钩到了玩家  
    if(str_comp(pCondition, "hooked_player") == 0)  
        return Cur.m_HookedPlayer != -1;  
  
    // 当前武器检测  
    if(str_comp(pCondition, "weapon_hammer") == 0)  
        return Cur.m_Weapon == 0;  
    if(str_comp(pCondition, "weapon_gun") == 0)  
        return Cur.m_Weapon == 1;  
    if(str_comp(pCondition, "weapon_shotgun") == 0)  
        return Cur.m_Weapon == 2;  
    if(str_comp(pCondition, "weapon_grenade") == 0)  
        return Cur.m_Weapon == 3;  
    if(str_comp(pCondition, "weapon_laser") == 0)  
        return Cur.m_Weapon == 4;  
  
    // 与任意其他玩家距离 < 60 像素（近似碰撞）  
    if(str_comp(pCondition, "collision") == 0)  
    {  
        const vec2 &MyPos = CharInfo.m_Position;  
        for(int i = 0; i < MAX_CLIENTS; i++)  
        {  
            if(i == LocalId) continue;  
            const CGameClient::CSnapState::CCharacterInfo &Other = GameClient()->m_Snap.m_aCharacters[i];  
            if(!Other.m_Active) continue;  
            if(distance(MyPos, Other.m_Position) < 38.0f)  
                return true;  
        }  
        return false;  
    }  
  
    // ── 来自 CClientData（DDNet 扩展）的条件 ──  
  
    // 冻结（FreezeEnd > 0 或 DeepFrozen）  
    if(str_comp(pCondition, "frozen") == 0)  
        return ClientData.m_FreezeEnd != 0 || ClientData.m_DeepFrozen;  
  
    // 深冻  
    if(str_comp(pCondition, "deep_frozen") == 0)  
        return ClientData.m_DeepFrozen;  
  
    // live frozen（移动被禁止）  
    if(str_comp(pCondition, "live_frozen") == 0)  
        return ClientData.m_LiveFrozen;  
  
    // super 模式  
    if(str_comp(pCondition, "super") == 0)  
        return ClientData.m_Super;  
  
    // 无敌  
    if(str_comp(pCondition, "invincible") == 0)  
        return ClientData.m_Invincible;  
  
    // 喷气背包  
    if(str_comp(pCondition, "jetpack") == 0)  
        return ClientData.m_Jetpack;  
  
    // solo 模式  
    if(str_comp(pCondition, "solo") == 0)  
        return ClientData.m_Solo;  
  
    // 无限钩  
    if(str_comp(pCondition, "endless_hook") == 0)  
        return ClientData.m_EndlessHook;  
  
    // 无限跳  
    if(str_comp(pCondition, "endless_jump") == 0)  
        return ClientData.m_EndlessJump;  
  
    // ── 来自 m_Snap.m_SpecInfo 的条件 ──  
  
    // 正在旁观  
    if(str_comp(pCondition, "spec") == 0)  
        return GameClient()->m_Snap.m_SpecInfo.m_Active;  
  
    // ── 来自 CClientData（DDNet 玩家扩展）的条件 ──  
  
    // 本地玩家 AFK  
    if(str_comp(pCondition, "afk") == 0)  
        return ClientData.m_Afk;  
  
    // 本地玩家已暂停  
    if(str_comp(pCondition, "paused") == 0)  
        return ClientData.m_Paused;  

	if(str_comp(pCondition, "hookable") == 0)  
	{  
		int LocalId = GameClient()->m_Snap.m_LocalClientId;  
		if(LocalId < 0) return false;  
		const CNetObj_Character &Cur = GameClient()->m_Snap.m_aCharacters[LocalId].m_Cur;  
		float Angle = Cur.m_Angle / 256.0f;  
		// 用本地鼠标方向（更精确）  
		vec2 Direction = normalize(vec2(GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy].x,  
									GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy].y));  
		vec2 Pos = vec2(Cur.m_X, Cur.m_Y);  
		vec2 OldPos = Pos + Direction * CCharacterCore::PhysicalSize() * 1.5f;  
		vec2 NewPos = Pos + Direction * GameClient()->m_aClients[LocalId].m_Predicted.m_Tuning.m_HookLength;  
		vec2 FinishPos;  
		int Hit = GameClient()->Collision()->IntersectLineTeleHook(OldPos, NewPos, &FinishPos, nullptr, nullptr);  
		return Hit != 0 && Hit != TILE_NOHOOK && Hit != -1;  
	}
  
    return false; // 未知条件，默认不触发  
}

void CControls::ConGetPlayer(IConsole::IResult *pResult, void *pUserData)  
{  
    CControls *pSelf = (CControls *)pUserData;  
    const char *pAction = pResult->GetString(0);  
  
    int LocalId = pSelf->GameClient()->m_Snap.m_LocalClientId;  
    if(LocalId < 0) return;  
  
    const vec2 &MyPos = pSelf->GameClient()->m_Snap.m_aCharacters[LocalId].m_Position;  
  
    // 找最近的玩家  
    int NearestId = -1;  
    float NearestDist = 1e9f;  
    for(int i = 0; i < MAX_CLIENTS; i++)  
    {  
        if(i == LocalId) continue;  
        const auto &Char = pSelf->GameClient()->m_Snap.m_aCharacters[i];  
        if(!Char.m_Active) continue;  
        float Dist = distance(MyPos, Char.m_Position);  
        if(Dist < NearestDist)  
        {  
            NearestDist = Dist;  
            NearestId = i;  
        }  
    }  
    if(NearestId < 0) return;  
  
    const CGameClient::CClientData &Client = pSelf->GameClient()->m_aClients[NearestId];  
    const vec2 &TheirPos = pSelf->GameClient()->m_Snap.m_aCharacters[NearestId].m_Position;  
  
    if(str_comp(pAction, "aim") == 0)  
    {  
        // 计算从自身到目标的方向向量  
        vec2 Dir = normalize(TheirPos - MyPos);  
        pSelf->m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)(Dir.x * 256.0f);  
        pSelf->m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)(Dir.y * 256.0f);  
    }  
    else if(str_comp(pAction, "skin") == 0)  
    {  
        // 复制皮肤名并触发重新发送  
        str_copy(g_Config.m_ClPlayerSkin, Client.m_aSkinName, sizeof(g_Config.m_ClPlayerSkin));  
        pSelf->GameClient()->SendInfo(false); // false = ChangeInfo 而非 StartInfo  
    }  
}