/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_CONTROLS_H

#include <base/vmath.h>

#include <engine/client.h>

#include <game/client/component.h>
#include <game/generated/protocol.h>

class CControls : public CComponent
{
public:
	float GetMinMouseDistance() const;
	float GetMaxMouseDistance() const;

	vec2 m_aMousePos[NUM_DUMMIES];
	vec2 m_aMousePosOnAction[NUM_DUMMIES];
	vec2 m_aTargetPos[NUM_DUMMIES];

	int m_aAmmoCount[NUM_WEAPONS];

	int64_t m_LastSendTime;
	CNetObj_PlayerInput m_aInputData[NUM_DUMMIES];
	CNetObj_PlayerInput m_aLastData[NUM_DUMMIES];
	int m_aInputDirectionLeft[NUM_DUMMIES];
	int m_aInputDirectionRight[NUM_DUMMIES];
	int m_aShowHookColl[NUM_DUMMIES];

	int64_t m_AutoRightEnd;  
	int64_t m_AutoLeftEnd;  
	int64_t m_AutoHookEnd;

	bool m_bRecording;  
	bool m_bReplaying;  
	int m_RecordTargetId;  
	 
	int m_ReplayIndex;

	struct SConditionalCmd  
	{  
		int64_t m_EndTime;  
		int m_MaxTriggers;                         // 最大触发次数，-1 表示无限  
		char m_aCondition[64];  
		char m_aCommand[IConsole::CMDLINE_LENGTH];  
	};
	std::vector<SConditionalCmd> m_vConditionalCmds;

	struct SDeferredCmd  
	{  
		int m_Count;                               // 剩余执行次数  
		char m_aCommand[IConsole::CMDLINE_LENGTH]; // 要执行的命令字符串  
	};  
	std::vector<SDeferredCmd> m_vDeferredCmds;

	struct SRecordedFrame  
	{  
		int m_Direction;  
		int m_TargetX;  
		int m_TargetY;  
		int m_Jump;  
		int m_Fire;  
		int m_Hook;  
		int m_WantedWeapon;  
		int m_NextWeapon;  
		int m_PrevWeapon;  
	};
	
	std::vector<SRecordedFrame> m_vRecordedFrames; 
	// 新增静态回调函数声明  
	static void ConAutoRight(IConsole::IResult *pResult, void *pUserData);  
	static void ConAutoLeft(IConsole::IResult *pResult, void *pUserData);  
	static void ConAutoJump(IConsole::IResult *pResult, void *pUserData);
	static void ConAutoSwitch(IConsole::IResult *pResult, void *pUserData);  
	static void ConAutoFire(IConsole::IResult *pResult, void *pUserData);  
	static void ConAutoHook(IConsole::IResult *pResult, void *pUserData);
	static void ConIf(IConsole::IResult *pResult, void *pUserData);
	static void ConFor(IConsole::IResult *pResult, void *pUserData);
	static void ConCancelIf(IConsole::IResult *pResult, void *pUserData);
	static void ConWhile(IConsole::IResult *pResult, void *pUserData);
	static void ConGetPlayer(IConsole::IResult *pResult, void *pUserData);
	static void ConMvrcd(IConsole::IResult *pResult, void *pUserData);   // 原 record，改名为 mvrcd  
	static void ConStop(IConsole::IResult *pResult, void *pUserData);  
	static void ConRedo(IConsole::IResult *pResult, void *pUserData);
	bool CheckCondition(const char *pCondition);

	CControls();
	int Sizeof() const override { return sizeof(*this); }

	void OnReset() override;
	void OnRender() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	void OnConsoleInit() override;
	virtual void OnPlayerDeath();

	int SnapInput(int *pData);
	void ClampMousePos();
	void ResetInput(int Dummy);

private:
	static void ConKeyInputState(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputCounter(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputSet(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputNextPrevWeapon(IConsole::IResult *pResult, void *pUserData);
	static void ConSetAimAngle(IConsole::IResult *pResult, void *pUserData);
};
#endif
