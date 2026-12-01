# impl: page_ai_chat stream throttle + hidden guard
1. stream_chunk now only appends to s_stream_text, sets s_stream_dirty and resumes the 40 ms lv_timer; widget work moved to stream_flush() (set_text_static + bubble_trim + bubble_scroll_to).
2. Flush is immediate for the first chunk and for chunks ending in 。！？；/newline (chunk_ends_sentence), so text still appears sentence by sentence; final text is byte-identical to before.
3. stream_finish() flushes first (so the last throttled piece is visible) then pauses the timer; timer is created once in ai_chat_create and starts paused.
4. Hidden page: stream_chunk returns before touching widgets, leaving dirty; ai_chat_on_event calls render_state() only when s_visible.
5. Buffer-full path flushes the old bubble before opening the fresh one, so capped tail text is not lost. Not built/tested (per instruction); risk: 100 ms worst-case latency on a chunk after resume.
