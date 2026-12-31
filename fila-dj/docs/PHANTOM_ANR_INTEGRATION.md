# Android ANR stabilization staging

Base: 401a2ed1bf6a770b3f2a46cdf22815f213c68572 (combined 170).

Merged reviewed changes from async: d1dea5e77471a0626eb03280e14389bde142fb1f; diag: c5037bc08e14b46eb790fd56325c6844f7ad39e9; link: 7beeb3fccaeecab2c00c114194b30c8ba56a1594; background: f2e5838bedd3a6f6381823058e4c764f6784af23; automate: 7aeec5dd0abb694fb891ed1a5dd5e78d199a2dac; library: 467d2e349e3878a61cb848cf73339b7da2348158.

Periodic checkpoint I/O now leaves GUI; bounded local trace summary; Android media playback service; Link continuity regression; monitor-safe Automate; bounded catalog scan batches and permission cancellation. Initial catalog commits still run on GUI. All six isolated Android and Windows build gates passed. Full integration CI required. Physical Build 164 ANRs not confirmed resolved; lock-screen, focus and desktop audio/controller retest required. No main promotion or DSP algorithm change. Antigravity UI optimization reviewed separately.
