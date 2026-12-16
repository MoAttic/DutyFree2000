// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>

#include <windows.h>
#include <mmsystem.h>
#include <xinput.h>
#include <atomic>
#include <thread>

namespace dfs::sys {
static HWAVEOUT audio;
static HANDLE audio_event;
static std::thread audio_thread;
static std::atomic<bool> audio_running;
static constexpr int kAudioBuffers = 6;
static WAVEHDR buffers[kAudioBuffers];
static int16_t samples[kAudioBuffers][2048];
static void (*consume)(int16_t *, size_t);

static void audio_pump() {
    while (audio_running.load(std::memory_order_acquire)) {
        for (auto &buffer : buffers) {
            if (!audio_running.load(std::memory_order_acquire)) return;
            if (buffer.dwFlags & WHDR_INQUEUE) continue;
            consume(reinterpret_cast<int16_t *>(buffer.lpData), buffer.dwBufferLength / 4);
            waveOutWrite(audio, &buffer, sizeof buffer);
        }
        WaitForSingleObject(audio_event, INFINITE);
    }
}

void audio_close() {
    audio_running.store(false, std::memory_order_release);
    if (audio_event) SetEvent(audio_event);
    if (audio_thread.joinable()) audio_thread.join();
    if (audio) {
        waveOutReset(audio);
        for (auto &buffer : buffers) waveOutUnprepareHeader(audio, &buffer, sizeof buffer);
        waveOutClose(audio);
        audio = nullptr;
    }
    if (audio_event) {
        CloseHandle(audio_event);
        audio_event = nullptr;
    }
}

bool audio_open(int rate, void (*pull)(int16_t *, size_t)) {
    audio_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!audio_event) return false;
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, DWORD(rate), DWORD(rate * 4), 4, 16, 0};
    if (waveOutOpen(&audio, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(audio_event), 0, CALLBACK_EVENT)) {
        audio_close();
        return false;
    }
    consume = pull;
    for (int i = 0; i < kAudioBuffers; ++i) {
        buffers[i] = {};
        buffers[i].lpData = reinterpret_cast<char *>(samples[i]);
        buffers[i].dwBufferLength = sizeof samples[i];
        if (waveOutPrepareHeader(audio, &buffers[i], sizeof(WAVEHDR))) {
            audio_close();
            return false;
        }
    }
    audio_running.store(true, std::memory_order_release);
    audio_thread = std::thread(audio_pump);
    return true;
}

static HDC window_dc;

static HWND open_game() {
    WNDCLASSW wc{};
    wc.style = CS_OWNDC;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DutyFree2000";
    wc.lpfnWndProc = DefWindowProcW;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc)) throw std::runtime_error("Window registration failed");
    HWND window = CreateWindowW(wc.lpszClassName, wc.lpszClassName, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 960, 720, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) throw std::runtime_error("Window creation failed");
    window_dc = GetDC(window);
    if (window_dc) SetStretchBltMode(window_dc, COLORONCOLOR);
    return window;
}

std::filesystem::path preferences() {
    std::filesystem::path system_dir;
    if (const char *local = std::getenv("LOCALAPPDATA"); local && *local) {
        system_dir = std::filesystem::path(local) / "DutyFree2000";
    } else {
        std::error_code ec;
        auto current = std::filesystem::current_path(ec);
        system_dir = ec ? std::filesystem::path{} : current;
    }
    return resolve_preferences_dir(executable_dir(), system_dir);
}

NativeInput native_frame(const uint32_t *pixels, Size size) {
    static HWND window = open_game();
    MSG event;
    while (PeekMessageW(&event, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&event);
        DispatchMessageW(&event);
    }
    if (!IsWindow(window)) std::exit(0);
    auto held = [](int key) { return GetForegroundWindow() == window && (GetAsyncKeyState(key) & 0x8000); };
    constexpr int keys[]{VK_TAB, 'C', 'V', VK_RETURN, VK_UP, VK_RIGHT, VK_DOWN, VK_LEFT,
                         'Q', 'E', 'Z', 'X', 'I', 'L', VK_SPACE, 'J'};
    NativeInput input;
    XINPUT_STATE state{};
    if (GetForegroundWindow() == window && XInputGetState(0, &state) == ERROR_SUCCESS) {
        auto &pad = state.Gamepad;
        constexpr WORD masks[]{XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB,
            XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_DOWN,
            XINPUT_GAMEPAD_DPAD_LEFT, 0, 0, XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
            XINPUT_GAMEPAD_Y, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_X};
        for (unsigned i = 0; i < 16; ++i)
            if (pad.wButtons & masks[i]) input.buttons |= 1u << i;
        if (pad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) input.buttons |= 1u << 8;
        if (pad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) input.buttons |= 1u << 9;
        auto axis = [](int value) { return std::abs(value) < 7849 ? 128 : std::clamp(128 + value / 256, 0, 255); };
        input.axes = {axis(pad.sThumbRX), axis(-pad.sThumbRY), axis(pad.sThumbLX), axis(-pad.sThumbLY)};
    }
    for (unsigned i = 0; i < 16; ++i)
        if (held(keys[i])) input.buttons |= 1u << i;
    if (held('D') || held('A')) input.axes[2] = 128 + 127 * (held('D') - held('A'));
    if (held('S') || held('W')) input.axes[3] = 128 + 127 * (held('S') - held('W'));
    struct { BITMAPINFOHEADER header; DWORD masks[3]; } info{
        {sizeof(BITMAPINFOHEADER), size.w, -size.h, 1, 32, BI_BITFIELDS, 0, 0, 0, 0, 0},
        {0xff, 0xff00, 0xff0000}};
    RECT rect{};
    GetClientRect(window, &rect);
    HDC dc = window_dc ? window_dc : GetDC(window);
    if (dc && rect.right > 0 && rect.bottom > 0) {
        StretchDIBits(dc, 0, 0, rect.right, rect.bottom, 0, 0, size.w, size.h, pixels,
                      reinterpret_cast<BITMAPINFO *>(&info), DIB_RGB_COLORS, SRCCOPY);
    }
    if (!window_dc && dc) ReleaseDC(window, dc);
    return input;
}
}
