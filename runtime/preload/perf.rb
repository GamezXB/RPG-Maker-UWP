# Performance fast path for Pokemon Essentials' custom TilemapRenderer.
#
# Preload scripts run before the game scripts. This file installs its patch on
# the first Graphics.update call, when TilemapRenderer exists. It must be lazy
# because this game's Main script uses its own loop and never calls rgss_main,
# so the core's postload scripts never run here.

module TilemapPerf
  class << self
    def install
      return if @installed
      unless defined?(TilemapRenderer) && TilemapRenderer.method_defined?(:update)
        return
      end
      unless prerequisites_ready?
        @installed = true
        $stdout.puts "[perf] Tilemap fast path disabled: required TilemapRenderer API not found"
        $stdout.flush
        return
      end
      @installed = true
      begin
        install_table_hooks
        install_tile_sprite_hooks
        install_renderer_hook
      rescue Exception => e
        # Never break the game if a future script version changes these classes.
        $stdout.puts "[perf] Tilemap fast path disabled: #{e.class}: #{e.message}"
        $stdout.flush
      end
    end

    # Check every class, method and constant the fast path calls before
    # patching anything. Other games with a different TilemapRenderer keep the
    # original renderer unchanged.
    def prerequisites_ready?
      return false unless defined?(::Table)
      return false unless ::Table.method_defined?(:[]=) && ::Table.method_defined?(:resize)
      return false unless defined?(TilemapRenderer::TileSprite)
      return false unless TilemapRenderer::TileSprite.method_defined?(:set_bitmap)
      return false unless TilemapRenderer.method_defined?(:check_if_screen_moved) &&
                          TilemapRenderer.method_defined?(:refresh_tile) &&
                          TilemapRenderer.method_defined?(:refresh_tile_frame)
      %i[ZOOM_X ZOOM_Y SOURCE_TILE_WIDTH SOURCE_TILE_HEIGHT
         DISPLAY_TILE_WIDTH DISPLAY_TILE_HEIGHT].each do |name|
        return false unless TilemapRenderer.const_defined?(name)
      end
      return false unless defined?(Game_Map::X_SUBPIXELS) && defined?(Game_Map::Y_SUBPIXELS)
      true
    end

    def install_table_hooks
      # Track writes to map tile tables. The original renderer scans all map
      # data every frame to find changed tiles; these hooks let the fast path
      # detect data changes without scanning.
      $__tmperf_data_version ||= 0
      ::Table.class_eval do
        unless method_defined?(:__tmperf_orig_set)
          alias_method :__tmperf_orig_set, :[]=

          def []=(*args)
            $__tmperf_data_version += 1
            __tmperf_orig_set(*args)
          end
        end

        unless method_defined?(:__tmperf_orig_resize)
          alias_method :__tmperf_orig_resize, :resize

          def resize(*args)
            $__tmperf_data_version += 1
            __tmperf_orig_resize(*args)
          end
        end
      end
    end

    def install_tile_sprite_hooks
      # Avoid redundant native Sprite setters when a tile keeps the same bitmap.
      TilemapRenderer::TileSprite.class_eval do
        unless method_defined?(:__tmperf_orig_set_bitmap)
          alias_method :__tmperf_orig_set_bitmap, :set_bitmap

          def set_bitmap(filename, tile_id, autotile, animated, priority, bitmap)
            unless @__tmperf_init_done
              self.zoom_x = TilemapRenderer::ZOOM_X
              self.zoom_y = TilemapRenderer::ZOOM_Y
              @__tmperf_init_done = true
            end
            if !@__tmperf_bitmap_set || !@__tmperf_bitmap.equal?(bitmap)
              self.bitmap = bitmap
              self.src_rect = Rect.new(0, 0, TilemapRenderer::SOURCE_TILE_WIDTH,
                                       TilemapRenderer::SOURCE_TILE_HEIGHT)
              @__tmperf_bitmap = bitmap
              @__tmperf_bitmap_set = true
            end
            vis = !bitmap.nil?
            if @__tmperf_visible != vis
              self.visible = vis
              @__tmperf_visible = vis
            end
            @filename = filename
            @tile_id = tile_id
            @is_autotile = autotile
            @animated = animated
            @priority = priority
            @shows_reflection = false
            @bridge = false
            @need_refresh = true
          end
        end
      end
    end

    def install_renderer_hook
      TilemapRenderer.class_eval do
        unless method_defined?(:__tmperf_orig_update)
          alias_method :__tmperf_orig_update, :update

          def update
            @tilesets.update
            @autotiles.update if @autotiles
            auto_changed = @autotiles.changed ? true : false
            if __tmperf_fast_safe?
              __tmperf_fast_update(auto_changed)
            else
              __tmperf_orig_update
              __tmperf_cache_state
            end
          end

          # Safe cases: data version and maps unchanged, no full refresh,
          # tone/color/viewport/bridge unchanged, and no zoom. Tone, viewport,
          # bridge, map, and data changes use the original renderer update.
          def __tmperf_fast_safe?
            return false if $__tmperf_data_version != @__tmperf_data_version
            return false if @need_refresh
            return false if @old_tone != @tone || @old_color != @color
            return false if @viewport.ox != @old_viewport_ox || @viewport.oy != @old_viewport_oy
            return false if $PokemonGlobal.bridge != @bridge
            return false if TilemapRenderer::ZOOM_X != 1 || TilemapRenderer::ZOOM_Y != 1
            factory = $map_factory
            return false unless factory
            maps = factory.maps
            cached_maps = @__tmperf_maps
            return false unless maps && cached_maps && maps.length == cached_maps.length
            maps.each_with_index do |map, index|
              return false unless map.equal?(cached_maps[index])
            end
            map = $game_map
            return false unless map && map.map_id == @current_map_id
            true
          end

          def __tmperf_fast_update(auto_changed)
            old_tx = @tile_offset_x
            old_ty = @tile_offset_y
            old_px = @pixel_offset_x
            old_py = @pixel_offset_y
            @screen_moved = false
            @screen_moved_vertically = false
            check_if_screen_moved
            dx_t = @tile_offset_x - old_tx
            dy_t = @tile_offset_y - old_ty
            update_x = (dx_t != 0) || (@pixel_offset_x != old_px)
            update_y = (dy_t != 0) || (@pixel_offset_y != old_py)
            has_shift = (dx_t != 0) || (dy_t != 0)
            if has_shift
              __tmperf_refresh_wrapped(dx_t, dy_t)
            end
            if update_x || update_y || auto_changed
              __tmperf_update_tiles(auto_changed, update_x, update_y, dy_t)
            end
            @autotiles.changed = false
          end

          # Move only visible tiles, and only on the screen axis that changed.
          # Pixel-only vertical movement keeps z values because tile z depends
          # on the grid row and priority, not on the pixel offset.
          def __tmperf_update_tiles(auto_changed, update_x, update_y, dy_t)
            w = TilemapRenderer::SOURCE_TILE_WIDTH
            h = TilemapRenderer::SOURCE_TILE_HEIGHT
            px = @pixel_offset_x
            py = @pixel_offset_y
            bridge_active = $PokemonGlobal.bridge && $PokemonGlobal.bridge > 0
            tiles = @tiles
            if update_x && update_y
              tiles.each_with_index do |col, i|
                x = i * w - px
                col.each_with_index do |coord, j|
                  y = j * h - py
                  coord.each do |tile|
                    next if tile.tile_id == 0
                    refresh_tile_frame(tile, tile.tile_id) if auto_changed && tile.animated
                    tile.x = x
                    tile.y = y
                    if dy_t != 0 && tile.priority != 0 && !tile.shows_reflection &&
                       !(tile.bridge && bridge_active)
                      tile.z = (j * h) + (tile.priority * h) + h + 1
                    end
                  end
                end
              end
            elsif update_x
              tiles.each_with_index do |col, i|
                x = i * w - px
                col.each do |coord|
                  coord.each do |tile|
                    next if tile.tile_id == 0
                    refresh_tile_frame(tile, tile.tile_id) if auto_changed && tile.animated
                    tile.x = x
                  end
                end
              end
            elsif update_y
              tiles.each_with_index do |col, _i|
                col.each_with_index do |coord, j|
                  y = j * h - py
                  coord.each do |tile|
                    next if tile.tile_id == 0
                    refresh_tile_frame(tile, tile.tile_id) if auto_changed && tile.animated
                    tile.y = y
                    if dy_t != 0 && tile.priority != 0 && !tile.shows_reflection &&
                       !(tile.bridge && bridge_active)
                      tile.z = (j * h) + (tile.priority * h) + h + 1
                    end
                  end
                end
              end
            else
              tiles.each do |col|
                col.each do |coord|
                  coord.each do |tile|
                    next if tile.tile_id == 0
                    refresh_tile_frame(tile, tile.tile_id) if tile.animated
                  end
                end
              end
            end
          end

          # check_if_screen_moved rotated whole columns/rows and set need_refresh
          # on them. Refresh only those wrapped cells, or clear them when no map
          # covers the cell, matching the original visited-cell behavior.
          def __tmperf_refresh_wrapped(dx_t, dy_t)
            w = @tiles.length
            h = @tiles[0].length
            col_lo = col_hi = nil
            if dx_t > 0
              delta = dx_t >= w ? w : dx_t
              col_lo = w - delta
              col_hi = w - 1
            elsif dx_t < 0
              delta = -dx_t >= w ? w : -dx_t
              col_lo = 0
              col_hi = delta - 1
            end
            row_lo = row_hi = nil
            if dy_t > 0
              delta = dy_t >= h ? h : dy_t
              row_lo = h - delta
              row_hi = h - 1
            elsif dy_t < 0
              delta = -dy_t >= h ? h : -dy_t
              row_lo = 0
              row_hi = delta - 1
            end
            ranges = []
            $map_factory.maps.each do |map|
              mdx = (map.display_x.to_f / Game_Map::X_SUBPIXELS).round
              mdy = (map.display_y.to_f / Game_Map::Y_SUBPIXELS).round
              tx = mdx / TilemapRenderer::DISPLAY_TILE_WIDTH
              ty = mdy / TilemapRenderer::DISPLAY_TILE_HEIGHT
              sx = [-tx, 0].max
              sy = [-ty, 0].max
              ex = [w - 1, map.width - tx - 1].min
              ey = [h - 1, map.height - ty - 1].min
              ranges << [map, tx, ty, sx, sy, ex, ey] if sx <= ex && sy <= ey
            end
            if col_lo
              (col_lo..col_hi).each do |i|
                (0...h).each do |j|
                  __tmperf_refresh_cell(i, j, ranges)
                end
              end
            end
            if row_lo
              (row_lo..row_hi).each do |j|
                (0...w).each do |i|
                  next if col_lo && i >= col_lo && i <= col_hi
                  __tmperf_refresh_cell(i, j, ranges)
                end
              end
            end
          end

          def __tmperf_clear_cell(coord)
            coord.each do |tile|
              tile.set_bitmap("", 0, false, false, 0, nil)
              tile.shows_reflection = false
              tile.bridge = false
            end
          end

          def __tmperf_refresh_cell(i, j, ranges)
            coord = @tiles[i][j]
            if ranges.empty?
              __tmperf_clear_cell(coord)
              return
            end
            covered = false
            ranges.each do |r|
              next unless i >= r[3] && i <= r[5] && j >= r[4] && j <= r[6]
              map = r[0]
              tile_x = i + r[1]
              tile_y = j + r[2]
              3.times do |layer|
                tile = coord[layer]
                tile_id = map.data[tile_x, tile_y, layer]
                refresh_tile(tile, i, j, map, layer, tile_id)
              end
              covered = true
            end
            __tmperf_clear_cell(coord) unless covered
          end

          def __tmperf_cache_state
            maps = $map_factory && $map_factory.maps
            @__tmperf_maps = maps ? maps.dup : nil
            @__tmperf_data_version = $__tmperf_data_version
          end
        end
      end
    end
  end
end

if defined?(Graphics) && Graphics.respond_to?(:update)
  module Graphics
    class << self
      unless method_defined?(:__tmperf_orig_graphics_update)
        alias_method :__tmperf_orig_graphics_update, :update

        def update(*args, **kwargs)
          TilemapPerf.install
          __tmperf_orig_graphics_update(*args, **kwargs)
        end
      end
    end
  end
end
