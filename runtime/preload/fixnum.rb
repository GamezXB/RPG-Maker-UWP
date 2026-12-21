# Ruby 3.2 removed the Fixnum/Bignum aliases. Old RGSS plugins still reference
# them (this game: Plugins/Luka's Scripting Utilities/script.rb:731).
# This preload script runs before the game's own scripts.
Fixnum = Integer unless defined?(Fixnum)
Bignum = Integer unless defined?(Bignum)

# RGSS1 defaults to 40 fps in mkxp-z. Essentials v21.1 measures waits, input,
# movement and animations with System.uptime, so the game can run at the 60 fps
# display rate instead of 40 fps with repeated frames.
if defined?(Graphics) && Graphics.respond_to?(:frame_rate=)
  Graphics.frame_rate = 60
end
