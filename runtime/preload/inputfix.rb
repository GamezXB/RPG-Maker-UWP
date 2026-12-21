# Compatibility shim for the mkxp-z libretro core.
#
# In RGSS1/RGSS2 games the core's native Input.pressex?, Input.triggerex?,
# Input.repeatex?, Input.releaseex?, Input.repeatcount and Input.timeex? only
# understand Integer scancodes for keys such as Enter, Backspace or Escape.
# RPG Maker XP games (for example Pokemon Essentials) call them with Symbol
# names like :RETURN, :BACKSPACE, :ESCAPE, :LEFT and :RIGHT. This preload maps
# those Symbol names to the SDL scancode numbers the core expects, and leaves
# every other call unchanged. RGSS3 games (where Symbols mean button codes and
# already work) are not touched.
module Input
  INPUT_SCANCODE_NAMES = {
    :A => 4, :AC_BACK => 270, :AC_BOOKMARKS => 274, :AC_FORWARD => 271, :AC_HOME => 269, :AC_REFRESH => 273,
    :AC_SEARCH => 268, :AC_STOP => 272, :AGAIN => 121, :ALTERASE => 153, :APOSTROPHE => 52, :APPLICATION => 101,
    :AUDIOMUTE => 262, :AUDIONEXT => 258, :AUDIOPLAY => 261, :AUDIOPREV => 259, :AUDIOSTOP => 260, :B => 5,
    :BACKSLASH => 49, :BACKSPACE => 42, :BRIGHTNESSDOWN => 275, :BRIGHTNESSUP => 276, :C => 6, :CALCULATOR => 266,
    :CANCEL => 155, :CAPSLOCK => 57, :CLEAR => 156, :CLEARAGAIN => 162, :COMMA => 54, :COMPUTER => 267,
    :COPY => 124, :CRSEL => 163, :CURRENCYSUBUNIT => 181, :CURRENCYUNIT => 180, :CUT => 123, :D => 7,
    :DECIMALSEPARATOR => 179, :DELETE => 76, :DISPLAYSWITCH => 277, :DOWN => 81, :E => 8, :EJECT => 281,
    :END => 77, :EQUALS => 46, :ESCAPE => 41, :EXECUTE => 116, :EXSEL => 164, :F => 9,
    :F1 => 58, :F10 => 67, :F11 => 68, :F12 => 69, :F13 => 104, :F14 => 105,
    :F15 => 106, :F16 => 107, :F17 => 108, :F18 => 109, :F19 => 110, :F2 => 59,
    :F20 => 111, :F21 => 112, :F22 => 113, :F23 => 114, :F24 => 115, :F3 => 60,
    :F4 => 61, :F5 => 62, :F6 => 63, :F7 => 64, :F8 => 65, :F9 => 66,
    :FIND => 126, :G => 10, :GRAVE => 53, :H => 11, :HELP => 117, :HOME => 74,
    :I => 12, :INSERT => 73, :INTERNATIONAL1 => 135, :INTERNATIONAL2 => 136, :INTERNATIONAL3 => 137, :INTERNATIONAL4 => 138,
    :INTERNATIONAL5 => 139, :INTERNATIONAL6 => 140, :INTERNATIONAL7 => 141, :INTERNATIONAL8 => 142, :INTERNATIONAL9 => 143, :J => 13,
    :K => 14, :KBDILLUMDOWN => 279, :KBDILLUMTOGGLE => 278, :KBDILLUMUP => 280, :KP_0 => 98, :KP_00 => 176,
    :KP_000 => 177, :KP_1 => 89, :KP_2 => 90, :KP_3 => 91, :KP_4 => 92, :KP_5 => 93,
    :KP_6 => 94, :KP_7 => 95, :KP_8 => 96, :KP_9 => 97, :KP_A => 188, :KP_AMPERSAND => 199,
    :KP_AT => 206, :KP_B => 189, :KP_BACKSPACE => 187, :KP_BINARY => 218, :KP_C => 190, :KP_CLEAR => 216,
    :KP_CLEARENTRY => 217, :KP_COLON => 203, :KP_COMMA => 133, :KP_D => 191, :KP_DBLAMPERSAND => 200, :KP_DBLVERTICALBAR => 202,
    :KP_DECIMAL => 220, :KP_DIVIDE => 84, :KP_E => 192, :KP_ENTER => 88, :KP_EQUALS => 103, :KP_EQUALSAS400 => 134,
    :KP_EXCLAM => 207, :KP_F => 193, :KP_GREATER => 198, :KP_HASH => 204, :KP_HEXADECIMAL => 221, :KP_LEFTBRACE => 184,
    :KP_LEFTPAREN => 182, :KP_LESS => 197, :KP_MEMADD => 211, :KP_MEMCLEAR => 210, :KP_MEMDIVIDE => 214, :KP_MEMMULTIPLY => 213,
    :KP_MEMRECALL => 209, :KP_MEMSTORE => 208, :KP_MEMSUBTRACT => 212, :KP_MINUS => 86, :KP_MULTIPLY => 85, :KP_OCTAL => 219,
    :KP_PERCENT => 196, :KP_PERIOD => 99, :KP_PLUS => 87, :KP_PLUSMINUS => 215, :KP_POWER => 195, :KP_RIGHTBRACE => 185,
    :KP_RIGHTPAREN => 183, :KP_SPACE => 205, :KP_TAB => 186, :KP_VERTICALBAR => 201, :KP_XOR => 194, :L => 15,
    :LALT => 226, :LANG1 => 144, :LANG2 => 145, :LANG3 => 146, :LANG4 => 147, :LANG5 => 148,
    :LANG6 => 149, :LANG7 => 150, :LANG8 => 151, :LANG9 => 152, :LCTRL => 224, :LEFT => 80,
    :LEFTBRACKET => 47, :LGUI => 227, :LSHIFT => 225, :M => 16, :MAIL => 265, :MEDIASELECT => 263,
    :MENU => 118, :MINUS => 45, :MODE => 257, :MUTE => 127, :N => 17, :NONUSBACKSLASH => 100,
    :NONUSHASH => 50, :NUMBER_0 => 39, :NUMBER_1 => 30, :NUMBER_2 => 31, :NUMBER_3 => 32, :NUMBER_4 => 33,
    :NUMBER_5 => 34, :NUMBER_6 => 35, :NUMBER_7 => 36, :NUMBER_8 => 37, :NUMBER_9 => 38, :NUMLOCKCLEAR => 83,
    :O => 18, :OPER => 161, :OUT => 160, :P => 19, :PAGEDOWN => 78, :PAGEUP => 75,
    :PASTE => 125, :PAUSE => 72, :PERIOD => 55, :POWER => 102, :PRINTSCREEN => 70, :PRIOR => 157,
    :Q => 20, :R => 21, :RALT => 230, :RCTRL => 228, :RETURN => 40, :RETURN2 => 158,
    :RGUI => 231, :RIGHT => 79, :RIGHTBRACKET => 48, :RSHIFT => 229, :S => 22, :SCROLLLOCK => 71,
    :SELECT => 119, :SEMICOLON => 51, :SEPARATOR => 159, :SLASH => 56, :SLEEP => 282, :SPACE => 44,
    :STOP => 120, :SYSREQ => 154, :T => 23, :TAB => 43, :THOUSANDSSEPARATOR => 178, :U => 24,
    :UNDO => 122, :UNKNOWN => 0, :UP => 82, :V => 25, :VOLUMEDOWN => 129, :VOLUMEUP => 128,
    :W => 26, :WWW => 264, :X => 27, :Y => 28, :Z => 29,
  }.freeze

  if const_defined?(:UP) && !const_get(:UP).is_a?(Symbol) &&
     respond_to?(:__inputfix_triggerex?)
    # Already installed; do not wrap a second time.
  elsif const_defined?(:UP) && !const_get(:UP).is_a?(Symbol)
    class << self
      alias_method :__inputfix_pressex?, :pressex?
      alias_method :__inputfix_triggerex?, :triggerex?
      alias_method :__inputfix_repeatex?, :repeatex?
      alias_method :__inputfix_releaseex?, :releaseex?
      alias_method :__inputfix_repeatcount, :repeatcount
      alias_method :__inputfix_timeex?, :timeex?

      def __inputfix_scancode(code)
        return code unless code.is_a?(Symbol)
        INPUT_SCANCODE_NAMES[code] || code
      end

      def pressex?(code)
        __inputfix_pressex?(__inputfix_scancode(code))
      end

      def triggerex?(code)
        __inputfix_triggerex?(__inputfix_scancode(code))
      end

      def repeatex?(code)
        __inputfix_repeatex?(__inputfix_scancode(code))
      end

      def releaseex?(code)
        __inputfix_releaseex?(__inputfix_scancode(code))
      end

      def repeatcount(code)
        __inputfix_repeatcount(__inputfix_scancode(code))
      end

      def timeex?(code)
        __inputfix_timeex?(__inputfix_scancode(code))
      end
    end
  end
end
