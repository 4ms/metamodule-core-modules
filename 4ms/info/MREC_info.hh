#pragma once
#include "helpers/4ms_elements.hh"
#include "CoreModules/elements/element_info.hh"

#include <array>

namespace MetaModule
{
// Proof of concept: hand-written layout, no artwork yet
struct MRECInfo : ModuleInfoBase {
    static constexpr std::string_view slug{"MREC"};
    static constexpr std::string_view description{"Multitrack Recorder"};
    static constexpr uint32_t width_hp = 10;
    static constexpr std::string_view svg_filename{"res/modules/MREC_artwork.svg"};
    static constexpr std::string_view png_filename{"4ms/fp/MREC.png"};

    using enum Coords;

    static constexpr std::array<Element, 24> Elements{{
		TSPDisplay{{to_mm<72>(10), to_mm<72>(28), TopLeft, "Status", "", to_mm<72>(124), to_mm<72>(16)}},
		TSPDisplay{{to_mm<72>(10), to_mm<72>(46), TopLeft, "File", "", to_mm<72>(124), to_mm<72>(16)}},
		MomentaryRGB7mm{{to_mm<72>(30), to_mm<72>(132), Center, "Record", ""}},
		GateJackInput4ms{{to_mm<72>(72), to_mm<72>(132), Center, "Rec Gate", ""}},
		AnalogJackOutput4ms{{to_mm<72>(114), to_mm<72>(132), Center, "Rec Out", ""}},
		AnalogJackInput4ms{{to_mm<72>(22), to_mm<72>(184), Center, "In 1", ""}},
		AnalogJackInput4ms{{to_mm<72>(55), to_mm<72>(184), Center, "In 2", ""}},
		AnalogJackInput4ms{{to_mm<72>(89), to_mm<72>(184), Center, "In 3", ""}},
		AnalogJackInput4ms{{to_mm<72>(122), to_mm<72>(184), Center, "In 4", ""}},
		AnalogJackInput4ms{{to_mm<72>(22), to_mm<72>(226), Center, "In 5", ""}},
		AnalogJackInput4ms{{to_mm<72>(55), to_mm<72>(226), Center, "In 6", ""}},
		AnalogJackInput4ms{{to_mm<72>(89), to_mm<72>(226), Center, "In 7", ""}},
		AnalogJackInput4ms{{to_mm<72>(122), to_mm<72>(226), Center, "In 8", ""}},
		AnalogJackInput4ms{{to_mm<72>(22), to_mm<72>(268), Center, "In 9", ""}},
		AnalogJackInput4ms{{to_mm<72>(55), to_mm<72>(268), Center, "In 10", ""}},
		AnalogJackInput4ms{{to_mm<72>(89), to_mm<72>(268), Center, "In 11", ""}},
		AnalogJackInput4ms{{to_mm<72>(122), to_mm<72>(268), Center, "In 12", ""}},
		AnalogJackInput4ms{{to_mm<72>(22), to_mm<72>(310), Center, "In 13", ""}},
		AnalogJackInput4ms{{to_mm<72>(55), to_mm<72>(310), Center, "In 14", ""}},
		AnalogJackInput4ms{{to_mm<72>(89), to_mm<72>(310), Center, "In 15", ""}},
		AnalogJackInput4ms{{to_mm<72>(122), to_mm<72>(310), Center, "In 16", ""}},
		AltParamChoiceLabeled{{{to_mm<72>(30), to_mm<72>(132), Center, "Channels", ""}, 5, 1}, {"1", "2", "4", "8", "16"}},
		AltParamChoiceLabeled{{{to_mm<72>(30), to_mm<72>(132), Center, "Buffer Size", ""}, 4, 1}, {"1MB", "2MB", "4MB", "8MB"}},
		GraphicDisplay{{to_mm<72>(10), to_mm<72>(64), TopLeft, "Meters", "", to_mm<72>(124), to_mm<72>(48)}},
}};

    enum class Elem {
        StatusDisplay,
        FileDisplay,
        RecordButton,
        RecGateIn,
        RecOut,
        In1,
        In2,
        In3,
        In4,
        In5,
        In6,
        In7,
        In8,
        In9,
        In10,
        In11,
        In12,
        In13,
        In14,
        In15,
        In16,
        ChannelsAltParam,
        BufferSizeAltParam,
        MetersDisplay,
    };

};
} // namespace MetaModule
