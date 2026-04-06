# Changelog

## v1.0.0
- Initial release
- Every object the player touches wobbles with a natural damped rotation (sine-eased, 6 swings) + a subtle scale pulse
- Connected structures bend as a unit — objects sharing an editor group wobble together with a wave delay, taller blocks sway more (tower-bending effect)
- Proximity fallback: ungrouped objects pull in nearby blocks within 80 px to bend together
- Player sways with a skew animation on every collision
- Death wobble: the object that killed you gets a harder hit (22°) on respawn
- All wobble state (position, rotation, scale, opacity) is fully restored on every respawn and level exit — no leftover mess
- **Enable Mod** setting: master on/off toggle
- **Physics Chaos Mode** setting: touched objects fall off screen with gravity, tumble, and fade away — WARNING: makes levels impossible to complete
