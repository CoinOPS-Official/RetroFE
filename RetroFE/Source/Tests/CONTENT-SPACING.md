# Content-based menu spacing

Custom menus may opt into `spacingMode="content" spacing="40"`.
The gap is measured in layout pixels between unrotated displayed content rectangles,
not between centres. Horizontal menus use widths; vertical menus use heights.
The selected slot keeps its XML anchor. Other slots retain font, alpha, layer,
cross-axis position and animation events, but content spacing owns the scroll axis.
Omitting spacingMode, or setting it to explicit, preserves existing behaviour.

Text is measured after title mapping, case conversion and letter spacing, using
the same measurement as drawing. Measurements are cached per component/style;
positions are calculated at allocation and scroll boundaries, not every frame.
Slot styling determines resting geometry; size animations may temporarily change gaps.
Do not animate the scroll-axis offsets separately in content mode.

Images include transparent canvas padding. Videos use their frame rectangle.
Declare width AND height to reserve space before asynchronous media is ready;
with only one dimension, spacing can settle after the aspect ratio becomes known.
Rotated/perspective silhouettes, pixel-alpha bounds and reflections are not measured.
Existing item slots are still required, including enough offscreen slots to cover
the widest visible arrangement. Content mode does not generate slots automatically.

```xml
<menu type="custom" textType="playlist" orientation="horizontal"
      spacingMode="content" spacing="40" scrollTime="0.20">
    <itemDefaults font="fonts/ScoutCond-Bold.otf" fontSize="30"
                  loadFontSize="32" letterSpacing="2.2" textFormat="uppercase"
                  x="center" y="1056" xOrigin="center" yOrigin="center"/>
    <item alpha="0.20"/>
    <item selected="true" alpha="0.36"/>
    <item alpha="0.20"/>
</menu>
```
