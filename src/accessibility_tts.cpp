/*
 * This file is part of EasyRPG Player.
 *
 * EasyRPG Player is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * EasyRPG Player is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with EasyRPG Player. If not, see <http://www.gnu.org/licenses/>.
 */

#include "accessibility_tts.h"

#ifdef _WIN32

#include <string>

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#if defined(__has_include)
#  if __has_include(<sapi.h>)
#    define EP_HAVE_SAPI 1
#  endif
#elif defined(_MSC_VER)
#  define EP_HAVE_SAPI 1
#endif

#ifdef EP_HAVE_SAPI
#  include <objbase.h>
#  include <sapi.h>
#endif

#include "output.h"
#include "utils.h"

namespace {
#ifdef EP_HAVE_SAPI
	// CLSID_SpVoice and IID_ISpVoice. Defined here so that sapi.lib is not required.
	const CLSID kSpVoiceClsid = {0x96749377, 0x3391, 0x11D2, {0x9E, 0xE3, 0x00, 0xC0, 0x4F, 0x79, 0x73, 0x96}};
	const IID kISpVoiceIid = {0x6C44DF74, 0x72B9, 0x4992, {0xA1, 0xEC, 0xEF, 0x99, 0x6E, 0x04, 0x22, 0xD4}};
#endif

	// Tolk (https://github.com/dkager/tolk)
	using TolkLoadFn = void (*)();
	using TolkIsLoadedFn = bool (*)();
	using TolkUnloadFn = void (*)();
	using TolkOutputFn = bool (*)(const wchar_t*, bool);
	using TolkSpeakFn = bool (*)(const wchar_t*, bool);
	using TolkSilenceFn = void (*)();

	// NVDA Controller Client (exports use the stdcall convention)
	using NvdaSpeakFn = long (WINAPI *)(const wchar_t*);
	using NvdaCancelFn = long (WINAPI *)();

	enum class Backend {
		None,
		Tolk,
		Nvda,
		Sapi,
	};

	struct SpeechState {
		bool initialized = false;
		Backend backend = Backend::None;

		HMODULE library = nullptr;

		TolkLoadFn tolk_load = nullptr;
		TolkIsLoadedFn tolk_is_loaded = nullptr;
		TolkUnloadFn tolk_unload = nullptr;
		TolkOutputFn tolk_output = nullptr;
		TolkSpeakFn tolk_speak = nullptr;
		TolkSilenceFn tolk_silence = nullptr;

		NvdaSpeakFn nvda_speak = nullptr;
		NvdaCancelFn nvda_cancel = nullptr;

#ifdef EP_HAVE_SAPI
		ISpVoice* sapi_voice = nullptr;
		bool com_initialized = false;
#endif
	};

	SpeechState state;

	/** @return the directory of the running executable, including the trailing backslash */
	std::wstring GetExecutableDirectory() {
		std::wstring path(MAX_PATH, L'\0');
		while (true) {
			const DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
			if (len == 0) {
				return {};
			}
			if (len < path.size() - 1) {
				path.resize(len);
				break;
			}
			if (path.size() >= 32768) {
				return {};
			}
			path.resize(path.size() * 2);
		}

		const auto pos = path.find_last_of(L"\\/");
		if (pos == std::wstring::npos) {
			return {};
		}
		return path.substr(0, pos + 1);
	}

	bool InitTolk(const std::wstring& directory) {
		HMODULE module = LoadLibraryW((directory + L"Tolk.dll").c_str());
		if (!module) {
			return false;
		}

		auto load = reinterpret_cast<TolkLoadFn>(GetProcAddress(module, "Tolk_Load"));
		auto is_loaded = reinterpret_cast<TolkIsLoadedFn>(GetProcAddress(module, "Tolk_IsLoaded"));
		auto unload = reinterpret_cast<TolkUnloadFn>(GetProcAddress(module, "Tolk_Unload"));
		auto output = reinterpret_cast<TolkOutputFn>(GetProcAddress(module, "Tolk_Output"));
		auto speak = reinterpret_cast<TolkSpeakFn>(GetProcAddress(module, "Tolk_Speak"));
		auto silence = reinterpret_cast<TolkSilenceFn>(GetProcAddress(module, "Tolk_Silence"));

		if (!load || !is_loaded || !unload || (!output && !speak)) {
			FreeLibrary(module);
			return false;
		}

		load();
		if (!is_loaded()) {
			unload();
			FreeLibrary(module);
			return false;
		}

		state.library = module;
		state.tolk_load = load;
		state.tolk_is_loaded = is_loaded;
		state.tolk_unload = unload;
		state.tolk_output = output;
		state.tolk_speak = speak;
		state.tolk_silence = silence;
		state.backend = Backend::Tolk;
		return true;
	}

	bool InitNvda(const std::wstring& directory) {
		HMODULE module = LoadLibraryW((directory + L"nvdaControllerClient64.dll").c_str());
		if (!module) {
			module = LoadLibraryW((directory + L"nvdaControllerClient.dll").c_str());
		}
		if (!module) {
			return false;
		}

		auto speak = reinterpret_cast<NvdaSpeakFn>(GetProcAddress(module, "nvdaController_speakText"));
		auto cancel = reinterpret_cast<NvdaCancelFn>(GetProcAddress(module, "nvdaController_cancelSpeech"));

		if (!speak) {
			FreeLibrary(module);
			return false;
		}

		state.library = module;
		state.nvda_speak = speak;
		state.nvda_cancel = cancel;
		state.backend = Backend::Nvda;
		return true;
	}

#ifdef EP_HAVE_SAPI
	bool InitSapi() {
		const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
			return false;
		}
		state.com_initialized = SUCCEEDED(com_result);

		ISpVoice* voice = nullptr;
		const HRESULT hr = CoCreateInstance(kSpVoiceClsid, nullptr, CLSCTX_ALL,
			kISpVoiceIid, reinterpret_cast<void**>(&voice));
		if (FAILED(hr) || !voice) {
			if (state.com_initialized) {
				CoUninitialize();
				state.com_initialized = false;
			}
			return false;
		}

		state.sapi_voice = voice;
		state.backend = Backend::Sapi;
		return true;
	}
#endif
} // anonymous namespace

void Accessibility::Init() {
	if (state.initialized) {
		return;
	}
	state.initialized = true;

	const std::wstring directory = GetExecutableDirectory();

	if (InitTolk(directory)) {
		Output::Debug("Accessibility: Using Tolk for speech output");
		return;
	}

	if (InitNvda(directory)) {
		Output::Debug("Accessibility: Using NVDA Controller Client for speech output");
		return;
	}

#ifdef EP_HAVE_SAPI
	if (InitSapi()) {
		Output::Debug("Accessibility: Using Windows SAPI for speech output");
		return;
	}
#endif

	Output::Debug("Accessibility: No speech backend available");
}

void Accessibility::Quit() {
	if (!state.initialized) {
		return;
	}

	switch (state.backend) {
		case Backend::Tolk:
			if (state.tolk_silence) {
				state.tolk_silence();
			}
			if (state.tolk_unload) {
				state.tolk_unload();
			}
			break;
		case Backend::Nvda:
			if (state.nvda_cancel) {
				state.nvda_cancel();
			}
			break;
		case Backend::Sapi:
			break;
		case Backend::None:
			break;
	}

#ifdef EP_HAVE_SAPI
	if (state.sapi_voice) {
		state.sapi_voice->Release();
		state.sapi_voice = nullptr;
	}
	if (state.com_initialized) {
		CoUninitialize();
		state.com_initialized = false;
	}
#endif

	if (state.library) {
		FreeLibrary(state.library);
		state.library = nullptr;
	}

	state.tolk_load = nullptr;
	state.tolk_is_loaded = nullptr;
	state.tolk_unload = nullptr;
	state.tolk_output = nullptr;
	state.tolk_speak = nullptr;
	state.tolk_silence = nullptr;
	state.nvda_speak = nullptr;
	state.nvda_cancel = nullptr;
	state.backend = Backend::None;
	state.initialized = false;
}

void Accessibility::Speak(const std::string& text, bool interrupt) {
	if (!state.initialized || text.empty()) {
		return;
	}

	const std::wstring wtext = Utils::ToWideString(text);
	if (wtext.empty()) {
		return;
	}

	switch (state.backend) {
		case Backend::Tolk:
			if (state.tolk_output) {
				state.tolk_output(wtext.c_str(), interrupt);
			} else if (state.tolk_speak) {
				state.tolk_speak(wtext.c_str(), interrupt);
			}
			break;
		case Backend::Nvda:
			if (interrupt && state.nvda_cancel) {
				state.nvda_cancel();
			}
			state.nvda_speak(wtext.c_str());
			break;
		case Backend::Sapi:
#ifdef EP_HAVE_SAPI
			if (state.sapi_voice) {
				const DWORD flags = SPF_ASYNC | (interrupt ? SPF_PURGEBEFORESPEAK : 0);
				state.sapi_voice->Speak(wtext.c_str(), flags, nullptr);
			}
#endif
			break;
		case Backend::None:
			break;
	}
}

#else

void Accessibility::Init() { }

void Accessibility::Quit() { }

void Accessibility::Speak(const std::string&, bool) { }

#endif
