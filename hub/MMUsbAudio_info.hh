#pragma once
#include "CoreModules/elements/element_info.hh"
#include "helpers/4ms_elements.hh"
#include "usb_audio_defs.hh"
#include <array>

namespace MetaModule
{
// The MetaModule's USB audio jacks (usb_audio_defs.hh), as a VCV Rack module
// placed next to the hub, like the Audio Expander. As with the hub, the jacks
// are named from the patch's point of view: USB In 1-16 bring audio from the
// computer into the patch (VCV outputs), USB Out 1-16 send audio to the
// computer (VCV inputs).
struct MMUsbAudioInfo : ModuleInfoBase {
	static constexpr std::string_view slug{"MMUsbAudio"};
	static constexpr std::string_view description{"MetaModule USB Audio"};
	static constexpr uint32_t width_hp = 12;
	static constexpr std::string_view svg_filename{"res/modules/MMUsbAudio_artwork.svg"};
	static constexpr std::string_view png_filename{"4ms/fp/MMUsbAudio.png"};

	using enum Coords;

	static constexpr std::array<Element, UsbAudio::NumInJacks + UsbAudio::NumOutJacks> Elements{{
		AnalogJackOutput4ms{{to_mm<72>(26.4), to_mm<72>(54), Center, "USB In 1", ""}},
		AnalogJackOutput4ms{{to_mm<72>(66.4), to_mm<72>(54), Center, "USB In 2", ""}},
		AnalogJackOutput4ms{{to_mm<72>(106.4), to_mm<72>(54), Center, "USB In 3", ""}},
		AnalogJackOutput4ms{{to_mm<72>(146.4), to_mm<72>(54), Center, "USB In 4", ""}},
		AnalogJackOutput4ms{{to_mm<72>(26.4), to_mm<72>(90), Center, "USB In 5", ""}},
		AnalogJackOutput4ms{{to_mm<72>(66.4), to_mm<72>(90), Center, "USB In 6", ""}},
		AnalogJackOutput4ms{{to_mm<72>(106.4), to_mm<72>(90), Center, "USB In 7", ""}},
		AnalogJackOutput4ms{{to_mm<72>(146.4), to_mm<72>(90), Center, "USB In 8", ""}},
		AnalogJackOutput4ms{{to_mm<72>(26.4), to_mm<72>(126), Center, "USB In 9", ""}},
		AnalogJackOutput4ms{{to_mm<72>(66.4), to_mm<72>(126), Center, "USB In 10", ""}},
		AnalogJackOutput4ms{{to_mm<72>(106.4), to_mm<72>(126), Center, "USB In 11", ""}},
		AnalogJackOutput4ms{{to_mm<72>(146.4), to_mm<72>(126), Center, "USB In 12", ""}},
		AnalogJackOutput4ms{{to_mm<72>(26.4), to_mm<72>(162), Center, "USB In 13", ""}},
		AnalogJackOutput4ms{{to_mm<72>(66.4), to_mm<72>(162), Center, "USB In 14", ""}},
		AnalogJackOutput4ms{{to_mm<72>(106.4), to_mm<72>(162), Center, "USB In 15", ""}},
		AnalogJackOutput4ms{{to_mm<72>(146.4), to_mm<72>(162), Center, "USB In 16", ""}},
		AnalogJackInput4ms{{to_mm<72>(26.4), to_mm<72>(212), Center, "USB Out 1", ""}},
		AnalogJackInput4ms{{to_mm<72>(66.4), to_mm<72>(212), Center, "USB Out 2", ""}},
		AnalogJackInput4ms{{to_mm<72>(106.4), to_mm<72>(212), Center, "USB Out 3", ""}},
		AnalogJackInput4ms{{to_mm<72>(146.4), to_mm<72>(212), Center, "USB Out 4", ""}},
		AnalogJackInput4ms{{to_mm<72>(26.4), to_mm<72>(248), Center, "USB Out 5", ""}},
		AnalogJackInput4ms{{to_mm<72>(66.4), to_mm<72>(248), Center, "USB Out 6", ""}},
		AnalogJackInput4ms{{to_mm<72>(106.4), to_mm<72>(248), Center, "USB Out 7", ""}},
		AnalogJackInput4ms{{to_mm<72>(146.4), to_mm<72>(248), Center, "USB Out 8", ""}},
		AnalogJackInput4ms{{to_mm<72>(26.4), to_mm<72>(284), Center, "USB Out 9", ""}},
		AnalogJackInput4ms{{to_mm<72>(66.4), to_mm<72>(284), Center, "USB Out 10", ""}},
		AnalogJackInput4ms{{to_mm<72>(106.4), to_mm<72>(284), Center, "USB Out 11", ""}},
		AnalogJackInput4ms{{to_mm<72>(146.4), to_mm<72>(284), Center, "USB Out 12", ""}},
		AnalogJackInput4ms{{to_mm<72>(26.4), to_mm<72>(320), Center, "USB Out 13", ""}},
		AnalogJackInput4ms{{to_mm<72>(66.4), to_mm<72>(320), Center, "USB Out 14", ""}},
		AnalogJackInput4ms{{to_mm<72>(106.4), to_mm<72>(320), Center, "USB Out 15", ""}},
		AnalogJackInput4ms{{to_mm<72>(146.4), to_mm<72>(320), Center, "USB Out 16", ""}},
	}};

	// Every jack of the largest firmware layout, whatever layout this is built with
	static_assert(UsbAudio::NumInJacks == 16 && UsbAudio::NumOutJacks == 16);

	enum class Elem {
		UsbIn1Out,
		UsbIn2Out,
		UsbIn3Out,
		UsbIn4Out,
		UsbIn5Out,
		UsbIn6Out,
		UsbIn7Out,
		UsbIn8Out,
		UsbIn9Out,
		UsbIn10Out,
		UsbIn11Out,
		UsbIn12Out,
		UsbIn13Out,
		UsbIn14Out,
		UsbIn15Out,
		UsbIn16Out,
		UsbOut1In,
		UsbOut2In,
		UsbOut3In,
		UsbOut4In,
		UsbOut5In,
		UsbOut6In,
		UsbOut7In,
		UsbOut8In,
		UsbOut9In,
		UsbOut10In,
		UsbOut11In,
		UsbOut12In,
		UsbOut13In,
		UsbOut14In,
		UsbOut15In,
		UsbOut16In,
	};
};
} // namespace MetaModule
