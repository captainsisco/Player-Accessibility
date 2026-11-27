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

#ifndef EP_ACCESSIBILITY_TTS_H
#define EP_ACCESSIBILITY_TTS_H

#include <string>

/**
 * Screen reader support.
 *
 * On Windows the speech backend is loaded dynamically from the directory of
 * the executable: Tolk.dll is preferred, followed by nvdaControllerClient64.dll.
 * When neither library is present the Windows Speech API (SAPI) is used.
 * On all other platforms these functions do nothing.
 */
namespace Accessibility {
	/**
	 * Initializes the text-to-speech backend.
	 * Calling this more than once has no effect.
	 */
	void Init();

	/**
	 * Releases the text-to-speech backend.
	 */
	void Quit();

	/**
	 * Sends a message to the screen reader.
	 *
	 * @param text UTF-8 encoded text to speak.
	 * @param interrupt when true, stops the current utterance before speaking.
	 */
	void Speak(const std::string& text, bool interrupt = true);
}

#endif
