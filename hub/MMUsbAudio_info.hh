#pragma once
#include "CoreModules/elements/element_info.hh"
#include "helpers/4ms_elements.hh"
#include "usb_audio_defs.hh"
#include <array>

namespace MetaModule
{
// The MetaModule's USB audio jacks (usb_audio_defs.hh), as a VCV Rack module
// placed next to the hub, like the Audio Expander. As with the hub, the jacks
// are named from the patch's point of view: USB In 1-4 bring audio from the
// computer into the patch (VCV outputs), USB Out 1-4 send audio to the
// computer (VCV inputs).
struct MMUsbAudioInfo : ModuleInfoBase {
	static constexpr std::string_view slug{"MMUsbAudio"};
	static constexpr std::string_view description{"MetaModule USB Audio"};
	static constexpr uint32_t width_hp = 6;
	static constexpr std::string_view svg_filename{"res/modules/MMUsbAudio_artwork.svg"};
	static constexpr std::string_view png_filename{"4ms/fp/MMUsbAudio.png"};

	using enum Coords;

	static constexpr std::array<Element, 8> Elements{{
		AnalogJackOutput4ms{{to_mm<72>(18.38), to_mm<72>(110), Center, "USB In 1", ""}},
		AnalogJackOutput4ms{{to_mm<72>(18.38), to_mm<72>(160), Center, "USB In 2", ""}},
		AnalogJackOutput4ms{{to_mm<72>(18.38), to_mm<72>(210), Center, "USB In 3", ""}},
		AnalogJackOutput4ms{{to_mm<72>(18.38), to_mm<72>(260), Center, "USB In 4", ""}},
		AnalogJackInput4ms{{to_mm<72>(61.9), to_mm<72>(110), Center, "USB Out 1", ""}},
		AnalogJackInput4ms{{to_mm<72>(61.9), to_mm<72>(160), Center, "USB Out 2", ""}},
		AnalogJackInput4ms{{to_mm<72>(61.9), to_mm<72>(210), Center, "USB Out 3", ""}},
		AnalogJackInput4ms{{to_mm<72>(61.9), to_mm<72>(260), Center, "USB Out 4", ""}},
	}};

	static_assert(UsbAudio::NumInJacks == 4 && UsbAudio::NumOutJacks == 4);

	enum class Elem {
		UsbIn1Out,
		UsbIn2Out,
		UsbIn3Out,
		UsbIn4Out,
		UsbOut1In,
		UsbOut2In,
		UsbOut3In,
		UsbOut4In,
	};
};
} // namespace MetaModule
