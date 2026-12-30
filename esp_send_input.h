#pragma once
#include <windows.h>

namespace esp_send_input
{
using Sender=UINT (WINAPI *)(UINT,LPINPUT,int);

struct Result
{
    UINT requested=0, inserted=0;
    DWORD error=0;
    bool complete() const { return inserted==requested; }
};

inline WORD actionKey(int vKey)
{
    if (vKey<=0 || vKey>=10000) return 0;
    if (vKey==201) return VK_SPACE;
    if (vKey==202) return VK_LSHIFT;
    if (vKey==203) return VK_RBUTTON;

    return VK_LBUTTON;
}

inline INPUT keyEvent(WORD key, bool down)
{
    INPUT input{};
    if (key==VK_LBUTTON || key==VK_RBUTTON)
    {
        input.type=INPUT_MOUSE;
        input.mi.dwFlags=key==VK_LBUTTON ? (down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP) :
            (down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP);
    }
    else
    {
        input.type=INPUT_KEYBOARD;
        input.ki.wScan=static_cast<WORD>(MapVirtualKeyW(key,MAPVK_VK_TO_VSC));
        input.ki.dwFlags=KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    }
    return input;
}

inline Result submit(INPUT *inputs, UINT count, Sender sender=::SendInput)
{
    if (!count) return {};
    SetLastError(ERROR_SUCCESS);
    const UINT inserted=sender(count,inputs,sizeof(INPUT));
    return {count,inserted,inserted==count ? ERROR_SUCCESS : GetLastError()};
}

inline Result chord(int mask, bool down, Sender sender=::SendInput)
{
    INPUT inputs[5]{};
    UINT count=0;
    constexpr WORD keys[4]={'W','A','S','D'};
    for (int i=0;i<4;++i)
        if (mask&(1<<i)) inputs[count++]=keyEvent(keys[i],down);
    inputs[count++]=keyEvent(VK_SPACE,down);
    return submit(inputs,count,sender);
}

inline Result action(WORD key, bool down, bool retrigger=false, Sender sender=::SendInput)
{
    INPUT inputs[2]{};
    UINT count=0;
    if (down && retrigger) inputs[count++]=keyEvent(key,false);
    inputs[count++]=keyEvent(key,down);
    return submit(inputs,count,sender);
}
}
