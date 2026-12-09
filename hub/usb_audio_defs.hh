#pragma once
#include "audio_expander_defs.hh"
#include "panel_medium_defs.hh"
#include <array>
#include <cstdint>
#include <string_view>

// USB audio: the MetaModule as a USB audio interface for a computer.
//
// The USB channels are patched like panel jacks: each has a panel jack id
// that comes after the Audio Expander's, so it can be mapped in a patch
// without depending on whether an Audio Expander is connected.
//
//  USB In 1-4:  audio the computer plays to the MetaModule. In a patch these are
//               inputs, like In 1-6: panel input ids 14..17
//  USB Out 1-4: audio the MetaModule sends to the computer (the computer records
//               it). In a patch these are outputs, like Out 1-8: panel output
//               ids 16..19
//
// The numbers here are stored in patch files: don't change them.
namespace MetaModule::UsbAudio
{

static constexpr uint32_t NumInJacks = 4;
static constexpr uint32_t NumOutJacks = 4;
static constexpr uint32_t NumJacks = NumInJacks + NumOutJacks;

// Full-scale USB audio (+/-1.0) is +/-10V on the patch side, as in VCV Rack's Audio module
static constexpr float VoltsAtFullScale = 10.f;

// Panel jack id of the first USB jack
static constexpr uint32_t FirstPanelInJack = PanelDef::NumUserFacingInJacks + AudioExpander::NumInJacks;	 // 14
static constexpr uint32_t FirstPanelOutJack = PanelDef::NumUserFacingOutJacks + AudioExpander::NumOutJacks; // 16

static constexpr std::array<std::string_view, NumInJacks> InJackNames{"USBIn1", "USBIn2", "USBIn3", "USBIn4"};
static constexpr std::array<std::string_view, NumInJacks> InJackAbbrevs{"U1", "U2", "U3", "U4"};

static constexpr std::array<std::string_view, NumOutJacks> OutJackNames{"USBOut1", "USBOut2", "USBOut3", "USBOut4"};
static constexpr std::array<std::string_view, NumOutJacks> OutJackAbbrevs{"U1", "U2", "U3", "U4"};

// USB jack index (0..3) <=> panel jack id

static constexpr uint32_t usb_to_panel_input(uint32_t usb_injack_idx) {
	return usb_injack_idx + FirstPanelInJack;
}

static constexpr uint32_t usb_to_panel_output(uint32_t usb_outjack_idx) {
	return usb_outjack_idx + FirstPanelOutJack;
}

static constexpr uint32_t panel_to_usb_input(uint32_t panel_injack_idx) {
	return panel_injack_idx - FirstPanelInJack;
}

static constexpr uint32_t panel_to_usb_output(uint32_t panel_outjack_idx) {
	return panel_outjack_idx - FirstPanelOutJack;
}

static constexpr bool is_usb_input(uint32_t panel_injack_idx) {
	return panel_injack_idx >= FirstPanelInJack && panel_injack_idx < FirstPanelInJack + NumInJacks;
}

static constexpr bool is_usb_output(uint32_t panel_outjack_idx) {
	return panel_outjack_idx >= FirstPanelOutJack && panel_outjack_idx < FirstPanelOutJack + NumOutJacks;
}

static constexpr std::string_view get_map_injack_name(uint32_t usb_injack_idx) {
	return usb_injack_idx < NumInJacks ? InJackNames[usb_injack_idx] : "?";
}

static constexpr std::string_view get_map_outjack_name(uint32_t usb_outjack_idx) {
	return usb_outjack_idx < NumOutJacks ? OutJackNames[usb_outjack_idx] : "?";
}

// For the VCV Rack patch writer: jack id on the USB module => panel jack id
static constexpr uint32_t get_map_injack_num(uint32_t usb_injack_idx) {
	return usb_to_panel_input(usb_injack_idx < NumInJacks ? usb_injack_idx : NumInJacks - 1);
}

static constexpr uint32_t get_map_outjack_num(uint32_t usb_outjack_idx) {
	return usb_to_panel_output(usb_outjack_idx < NumOutJacks ? usb_outjack_idx : NumOutJacks - 1);
}

static_assert(FirstPanelInJack == 14);
static_assert(FirstPanelOutJack == 16);

} // namespace MetaModule::UsbAudio
