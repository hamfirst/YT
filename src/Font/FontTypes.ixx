export module YT:FontTypes;

import std;

import :Types;
import :BlockTable;

namespace YT
{
    export struct FontHandle : public BlockTableHandle
    {
    };

    export constexpr FontHandle InvalidFontHandle = MakeCustomBlockTableHandle<FontHandle>(InvalidBlockTableHandle);

    export class FontManager;

    export class DeferredFontLoad;
}
