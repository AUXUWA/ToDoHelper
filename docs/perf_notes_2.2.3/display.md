# Display / UI smoothness audit — READ-ONLY (perf/ui-smoothness worktree)

## VERDICT (VERIFIED)
TRIPLE_FULL forces **every** refresh to be a full 800x480 render + full-screen flush
(768,000 B = 750 KiB at RGB565). No dirty-rect economy exists. Per-frame cost scales
with screen area, always.

Evidence chain:
- components/bsp/src/th_bsp.c:193  tear_avoid_mode = TRIPLE_FULL (chosen to keep LVGL
  draw buffers out of internal RAM; PARTIAL modes take 80 KB internal, see :174-192).
- managed_components/espressif__esp_lvgl_adapter/src/display/display_manager.c:1628
  (pick_render_mode) FULL for TRIPLE_FULL; :1435 required_buffer_count = 2 draw buffers;
  :1466-1476 default_buffer_pixels -> full_pixels (w*h) in FULL mode;
  :722-728 lv_display_set_buffers(..., LV_DISPLAY_RENDER_MODE_FULL), buf_bytes =
  800*480*2.
- managed_components/lvgl__lvgl/src/core/lv_refr.c:313-319 **the decisive fact**
  `if(disp->render_mode == LV_DISPLAY_RENDER_MODE_FULL) { disp->inv_areas[0] = scr_area;
  inv_p = 1; ... }` — any invalidation is collapsed to the whole screen (comment:
  "If there were at least 1 invalid area in full refresh mode, redraw the whole screen").
- lv_refr.c:825-829 + :858-878 — FULL mode renders into buf_area = whole screen,
  refr_area(inv_area) then draw_buf_flush(); lv_refr.c:1402 flush_cb receives
  disp->refreshed_area = full screen; :1438 flush_cb(disp, &offset_area, px_map).
- Flush entry: display_manager.c:586-606 -> bridge->flush -> bridge/v9/lvgl_bridge_v9.c
  display_bridge_v9_flush_triple_full (:351).

## Cost of a "small change" (moving a 40x40 eye) — per frame
- Render area: 384,000 px (100%), not 1,600 px (0.42%). ~240x more SW raster work
  (LVGL software renderer, LV_DRAW_SW_DRAW_UNIT_CNT forced to 1 when PPA on).
- Flush bytes: 768,000 B every frame (2 buffers alternate, panel has 3 FBs).
- Full-frame path per frame: SW draw full screen -> flush of full area -> PPA
  convert/copy (ppa accel initialised at display_manager.c:758-761
  lvgl_port_ppa_v9_init when enable_ppa_accel) -> esp_panel draw_bitmap -> DMA out of
  PSRAM. Any full-screen memcpy of 750 KiB at ~1-2 GB/s PSRAM bandwidth = ~0.4-0.75 ms
  of pure bandwidth, plus PPA pass and cache writeback of the dirty buffer.
- HYPOTHESIS (needs 1 read of flush_triple_full body, appended verbatim below): in
  FULL mode the panel FB likely IS the LVGL draw buffer (zero-copy, no memcpy), i.e.
  cost = SW render (dominant) + PPA/cache writeback, not an extra copy. If instead a
  source->FB PPA blit per frame exists, add a second full 750 KiB pass/frame.

## Refresh cadence
- CONFIG_LV_DEF_REFR_PERIOD=15 (sdkconfig.defaults:171) -> 66 Hz timer ceiling, not a
  guarantee; with a full-screen SW render + full flush, achievable fps is bounded by
  render+flush time, so animation frames are effectively skipped/dropped, not partial.
- No per-animation partial path exists in FULL mode: each lv_timer_handler pass that
  changes anything pays the full frame.
- Flush is blocking on the LVGL task unless the adapter buffers (double-buffer swap at
  lv_refr.c:1405-1416 + wait_for_flushing :1390) — LVGL waits for the previous flush
  before starting the next, so panel DMA time is added to the critical path each frame.

## Input (components/bsp/src/th_bsp_input.c)
- Idle poll: lv_timer created at :188 with TH_BSP_IDLE_POLL_MS; callback
  idle_timer_cb (:138-162) calls lv_display_get_inactive_time() then th_bsp_poll_idle()
  (:123) which compares sys_time_ms() and only acts on timeout. Runs inside the LVGL
  task with the adapter lock held (:152-157). Cost per tick is tiny (two clock reads)
  but it wakes the LVGL task ~30x/s and, being an lv_timer in the same handler, it
  forces lv_timer_handler() wakes that are otherwise idle -> measurable idle-power /
  latency cost, NOT a per-frame 750 KiB cost (it does not invalidate).
- Fix: keep the lv_timer but raise its period adaptively (e.g. 500 ms) or arm a one-shot
  at (timeout - idle_ms) and re-arm on activity; touch/button events already update
  s_last_activity_ms (:100).

## Backlight dim overlay (components/bsp/src/th_bsp.c:80-140)
- A single 100%x100% black lv_obj on lv_layer_top (:89-104), created lazily
  (dim_ensure_locked :83 returns early if s_dim != NULL), bg_opa set only on brightness
  change (:122). So creation is once; but while opa>0 the layer_top object is
  re-blended over the whole screen on every full repaint, and each brightness change
  invalidates the full screen (FULL mode => whole 800x480 re-render + 768 KB flush).
- Fix: prefer real backlight PWM steps when the panel supports it (already the primary
  path, :135 comment); use the overlay only as fallback, and quantise brightness to a
  few steps to limit how often the full-screen blend is re-rasterised.

## Fix candidates (ordered by gain/risk)
1. DOUBLE_PARTIAL / PARTIAL for the animated screen only (+ keep FULL for the 3 static
   screens): per-frame work drops from 384k px to the dirty rect. Risk: 80 KB internal
   RAM (th_bsp.c:174-192) breaks WiFi/SDMMC DMA. Gain: ~10-100x on small animations.
2. Keep TRIPLE_FULL but reduce invalidation scope is impossible in FULL mode (LVGL
   collapses to scr_area, lv_refr.c:313-319) — must change render mode.
3. Cut the number of 15 ms frames that dirty anything (animation period >= 33 ms,
   coalesce property changes into one invalidate per frame).
4. PPA: ensure the accel path is used for the blend/convert and that no extra memcpy of
   the 750 KiB frame exists.

---
## Verbatim: display_bridge_v9_flush_triple_full
static void display_bridge_v9_flush_triple_full(esp_lv_adapter_display_bridge_v9_t *impl,
                                                lv_display_t *disp,
                                                const lv_area_t *area,
                                                uint8_t *color_map)
{
    (void)area;
    esp_lcd_panel_handle_t panel_handle = impl->panel;

    /* Switch the current LCD frame buffer to `color_map` */
    esp_err_t ret = display_lcd_blit_full(panel_handle, &impl->runtime, color_map);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Blit failed: %s", esp_err_to_name(ret));
    } else {
        display_bridge_pipeline_mark_buf_busy(&impl->pipeline, color_map);

        struct display_pipeline_buf *next = display_bridge_pipeline_wait_free_buf(&impl->pipeline);
        if (!next) {
            display_manager_flush_ready(disp);
            return;
        }
        if (disp->buf_act == disp->buf_1) {
            disp->buf_2->data = next->buffer;
        } else {
            disp->buf_1->data = next->buffer;
        }
    }

    display_manager_flush_ready(disp);
}

/**
 * @brief Double buffering with direct mode
 */
static void display_bridge_v9_flush_double_direct(esp_lv_adapter_display_bridge_v9_t *impl,
                                                  lv_display_t *disp,
                                                  const lv_area_t *area,
                                                  uint8_t *color_map)
{
    (void)area;
    esp_lcd_panel_handle_t panel_handle = impl->panel;

    /* Action after last area refresh */
    if (lv_display_flush_is_last(disp)) {
        display_bridge_vsync_record_flush_post(&impl->vsync_timing);
        ulTaskNotifyValueClear(NULL, ULONG_MAX);
        esp_err_t ret = display_lcd_blit_full(panel_handle, &impl->runtime, color_map);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Blit failed: %s", esp_err_to_name(ret));
            display_manager_flush_ready(disp);
            return;
        }

        /* Waiting for the last frame buffer to complete transmission */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }

    display_manager_flush_ready(disp);
}

/**
 * @brief Triple buffering with partial differential update
 */
static void display_bridge_v9_flush_triple_diff(esp_lv_adapter_display_bridge_v9_t *impl,
                                                lv_display_t *disp,
                                                const lv_area_t *area,
                                                uint8_t *color_map)
{
    esp_lcd_panel_handle_t panel = impl->panel;
    const uint8_t color_bytes = bridge_color_bytes(impl);
    const uint16_t lvgl_port_h_res = bridge_h_res(impl);
    const int bytes_per_pixel = color_bytes;
    const int bytes_per_line = lvgl_port_h_res * bytes_per_pixel;
    const int rect_w = area->x2 - area->x1 + 1;
    const int rect_h = area->y2 - area->y1 + 1;
    const int copy_bytes = rect_w * bytes_per_pixel;

    /*
     * In PARTIAL mode, LVGL reshapes the draw buffer before each flush, so
     * the stride is based on the flush area width, not the full display width.
     */
    const int src_stride = (int)disp->buf_act->header.stride;

#if SOC_DMA2D_SUPPORTED
    uint16_t lvgl_port_v_res = bridge_v_res(impl);

    if (src_stride % bytes_per_pixel == 0 &&
            display_bridge_dma2d_window_is_compatible(color_map,
                                                      src_stride / bytes_per_pixel,
                                                      0,
                                                      rect_w,
                                                      color_bytes) &&
