# ARPG client

The desktop client owns the GLFW platform, Vulkan renderer, runtime client, and
fixed loop in that lifetime order. M4 renders the indexed cube using camera
values supplied at render cadence; the renderer does not own or mutate
authoritative simulation state.

Bounded smoke modes cover platform-only ticks, renderer-backed ticks, exact
presentation counts, and resize/recreation validation. The normal client runs
until Escape or a platform close request.
