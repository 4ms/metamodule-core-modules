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
//  USB In 1-N:  audio the computer plays to the MetaModule. In a patch these are
//               inputs, like In 1-6: panel input ids 14..(13+N)
//  USB Out 1-M: audio the MetaModule sends to the computer (the computer records
//               it). In a patch these are outputs, like Out 1-8: panel output
//               ids 16..(15+M)
//
// N x M is 4x4 by default. The firmware can be built with 8x8, 12x16 or 16x16
// (USB_AUDIO_CHANS in firmware/CMakeLists.txt defines USB_AUDIO_PLAYBACK_CHANS
// and USB_AUDIO_CAPTURE_CHANS). A bigger layout only adds ids after the
// existing ones, so a 4x4 patch means the same thing in every layout.
//
// The numbers here are stored in patch files: don't change them.
namespace MetaModule::UsbAudio
{

static constexpr uint32_t MaxInJacks = 16;
static constexpr uint32_t MaxOutJacks = 16;

#if defined(USB_AUDIO_PLAYBACK_CHANS) && defined(USB_AUDIO_CAPTURE_CHANS)
static constexpr uint32_t NumInJacks = USB_AUDIO_PLAYBACK_CHANS;
static constexpr uint32_t NumOutJacks = USB_AUDIO_CAPTURE_CHANS;
#else
static constexpr uint32_t NumInJacks = 4;
static constexpr uint32_t NumOutJacks = 4;
#endif
static_assert(NumInJacks >= 1 && NumInJacks <= MaxInJacks);
static_assert(NumOutJacks >= 1 && NumOutJacks <= MaxOutJacks);
static constexpr uint32_t NumJacks = NumInJacks + NumOutJacks;

// Full-scale USB audio (+/-1.0) is +/-10V on the patch side, as in VCV Rack's Audio module
static constexpr float VoltsAtFullScale = 10.f;

// Panel jack id of the first USB jack
static constexpr uint32_t FirstPanelInJack = PanelDef::NumUserFacingInJacks + AudioExpander::NumInJacks;	 // 14
static constexpr uint32_t FirstPanelOutJack = PanelDef::NumUserFacingOutJacks + AudioExpander::NumOutJacks; // 16

namespace Detail
{
static constexpr std::array<std::string_view, MaxInJacks> InNames{
	"USBIn1", "USBIn2", "USBIn3", "USBIn4", "USBIn5", "USBIn6", "USBIn7", "USBIn8",
	"USBIn9", "USBIn10", "USBIn11", "USBIn12", "USBIn13", "USBIn14", "USBIn15", "USBIn16"};
static constexpr std::array<std::string_view, MaxOutJacks> OutNames{
	"USBOut1", "USBOut2", "USBOut3", "USBOut4", "USBOut5", "USBOut6", "USBOut7", "USBOut8",
	"USBOut9", "USBOut10", "USBOut11", "USBOut12", "USBOut13", "USBOut14", "USBOut15", "USBOut16"};
static constexpr std::array<std::string_view, MaxOutJacks> Abbrevs{
	"U1", "U2", "U3", "U4", "U5", "U6", "U7", "U8", "U9", "U10", "U11", "U12", "U13", "U14", "U15", "U16"};

template<size_t N>
static constexpr std::array<std::string_view, N> first(std::array<std::string_view, MaxOutJacks> const &all) {
	std::array<std::string_view, N> a{};
	for (size_t i = 0; i < N; i++)
		a[i] = all[i];
	return a;
}
} // namespace Detail

static constexpr auto InJackNames = Detail::first<NumInJacks>(Detail::InNames);
static constexpr auto InJackAbbrevs = Detail::first<NumInJacks>(Detail::Abbrevs);

static constexpr auto OutJackNames = Detail::first<NumOutJacks>(Detail::OutNames);
static constexpr auto OutJackAbbrevs = Detail::first<NumOutJacks>(Detail::Abbrevs);

// USB jack index (0..N-1) <=> panel jack id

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
