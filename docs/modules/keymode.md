---
title: Keymode
description: Options and usage for the Keymode module in mangobar.
---

Shows the current keymode from mangowm IPC.

```jsonc
"modules-right": ["keymode"],

"keymode": {
    "format": "{}"
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | `{}` | Format; `{}` is replaced with the keymode name |

## Styling

```css
#keymode {
    background: linear-gradient(to top, #83a598, mix(#83a598, #fbf1c7, 0.3));
    color: #1b1a1a;
}
```
