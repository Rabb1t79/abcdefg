#include "topbot/win32_input.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <thread>

namespace topbot {
namespace {
WORD virtual_key(Action action) {
    switch(action) {
    case Action::Left: return VK_LEFT;
    case Action::Right: return VK_RIGHT;
    case Action::Down: return VK_DOWN;
    case Action::RotateCW: return VK_UP;
    case Action::RotateCCW: return 'Z';
    case Action::HardDrop: return VK_SPACE;
    case Action::Hold: return 'C';
    }
    return 0;
}
bool emit_key(WORD vk,bool key_up) {
    const UINT scan=MapVirtualKeyW(vk,MAPVK_VK_TO_VSC_EX);
    if(scan==0) return false;
    INPUT input{};
    input.type=INPUT_KEYBOARD;
    input.ki.wVk=0;
    input.ki.wScan=static_cast<WORD>(scan&0xffu);
    input.ki.dwFlags=KEYEVENTF_SCANCODE | ((scan&0xff00u)?KEYEVENTF_EXTENDEDKEY:0u)
        | (key_up?KEYEVENTF_KEYUP:0u);
    return SendInput(1,&input,sizeof(INPUT))==1;
}
}

bool Win32Input::send(Action action,std::chrono::milliseconds hold) {
    const auto index=static_cast<std::size_t>(action);
    if(index>=pressed_.size()) return false;
    const WORD vk=virtual_key(action);
    if(vk==0) return false;
    // Recover a previous partial SendInput failure before pressing the same key again.
    if(pressed_[index] && emit_key(vk,true)) pressed_[index]=false;
    if(!emit_key(vk,false)) return false;
    pressed_[index]=true;
    if(hold.count()>0) std::this_thread::sleep_for(hold);
    if(!emit_key(vk,true)) return false;
    pressed_[index]=false;
    return true;
}

void Win32Input::release_all() noexcept {
    constexpr Action actions[]{Action::Left,Action::Right,Action::Down,Action::RotateCW,
                               Action::RotateCCW,Action::HardDrop,Action::Hold};
    for(std::size_t i=0;i<pressed_.size();++i) {
        if(!pressed_[i]) continue;
        const WORD vk=virtual_key(actions[i]);
        if(vk!=0 && emit_key(vk,true)) pressed_[i]=false;
    }
}

} // namespace topbot
#else
#include <thread>
namespace topbot {
bool Win32Input::send(Action,std::chrono::milliseconds) { return false; }
void Win32Input::release_all() noexcept {}
}
#endif
