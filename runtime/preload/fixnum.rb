# Ruby 3.2 removed the Fixnum/Bignum aliases. Old RGSS plugins still reference
# them (this game: Plugins/Luka's Scripting Utilities/script.rb:731).
# This preload script runs before the game's own scripts.
Fixnum = Integer unless defined?(Fixnum)
Bignum = Integer unless defined?(Bignum)
