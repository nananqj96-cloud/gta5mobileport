# Upstream game and local changes

The game is adapted from [shop-simulator-3d-game](https://github.com/semenseredenko00-netizen/shop-simulator-3d-game), commit `0c5234b25991441366c5af6c18ad2c96f791214e`, by semenseredenko00-netizen, under the MIT license in this directory. The original unmodified HTML is retained here.

The embedded version is `../../web/supermarket_fire.html`. Aetherix changes the title and interface language, hosts the Three.js dependency locally, fixes movement / interaction direction and repeats on invisible products, and adds controller stick and Cross/A support plus an extinguishable fire event, restocking, a pause/play menu, and persistent accessibility/gameplay settings. Three.js 0.166.1 is MIT-licensed; its license is in `../threejs/LICENSE` and the local module is `../../web/three.module.min.js`.

This is a small 3D shop demo, not Nokta Games' proprietary Supermarket Simulator, the fire event is an Aetherix modification.
