-- Colours, fonts and the scale from the 1280 x 800 design to the window.
local theme = { width = 1280, height = 800, scale = 1, left = 0, top = 0 }

local function rgb(hex, alpha)
  return {
    tonumber(hex:sub(1, 2), 16) / 255, tonumber(hex:sub(3, 4), 16) / 255, tonumber(hex:sub(5, 6), 16) / 255, alpha or 1,
  }
end
theme.rgb = rgb

theme.color = {
  back = rgb("0B2A2B"), panel = rgb("113839"), raised = rgb("184748"), hover = rgb("205758"), line = rgb("2C6262"),
  field = rgb("08201F"), cream = rgb("FBF1DC"), soft = rgb("B9CDBF"), mint = rgb("8FE3B4"), mint_dark = rgb("0D3A30"),
  mint_hover = rgb("ACF0C8"), amber = rgb("F6C56B"), water = rgb("7CC9E8"), coral = rgb("F29A7E"), brass = rgb("B98A45"),
}

-- System faces with a warm drawing; LÖVE's own font has the accents too.
local DISPLAY = {
  "/System/Library/Fonts/NewYork.ttf", "/System/Library/Fonts/Supplemental/Georgia.ttf",
  "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf", "/usr/share/fonts/TTF/DejaVuSerif.ttf",
}
local HEADING = { "/System/Library/Fonts/Supplemental/Georgia.ttf", DISPLAY[3], DISPLAY[4] }
local BODY = {
  "/System/Library/Fonts/SFNSRounded.ttf", "/System/Library/Fonts/Supplemental/Trebuchet MS.ttf",
  "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
  "/usr/share/fonts/TTF/DejaVuSans.ttf",
}

local function face(paths)
  for _, path in ipairs(paths) do
    local file = io.open(path, "rb")
    if file then
      local data = love.filesystem.newFileData(file:read("*a"), "font.ttf")
      file:close()
      if pcall(love.graphics.newFont, data, 16) then return data end
    end
  end
end

local faces, fonts = nil, {}

function theme.resize(width, height)
  local scale = math.min(width / theme.width, height / theme.height)
  if scale ~= theme.scale then fonts = {} end
  theme.scale = scale
  theme.left = math.floor((width - theme.width * scale) / 2 + 0.5)
  theme.top = math.floor((height - theme.height * scale) / 2 + 0.5)
end

function theme.to_design(x, y) return (x - theme.left) / theme.scale, (y - theme.top) / theme.scale end

function theme.font(kind, size)
  faces = faces or { display = face(DISPLAY), heading = face(HEADING), body = face(BODY) }
  local key = kind .. size
  if not fonts[key] then
    -- Rasterised at the window's scale and drawn back down: always sharp.
    local pixels = math.max(6, size * theme.scale)
    fonts[key] = faces[kind] and love.graphics.newFont(faces[kind], pixels) or love.graphics.newFont(pixels)
    fonts[key]:setLineHeight(1.18)
  end
  return fonts[key]
end

function theme.text_width(text, kind, size) return theme.font(kind, size):getWidth(text) / theme.scale end
function theme.text_height(kind, size) return theme.font(kind, size):getHeight() / theme.scale end

function theme.lines(text, width, kind, size)
  local _, lines = theme.font(kind, size):getWrap(text, width * theme.scale)
  return lines
end

function theme.set(color, alpha) love.graphics.setColor(color[1], color[2], color[3], (color[4] or 1) * (alpha or 1)) end

-- Text in design units; width and align are optional.
function theme.text(text, x, y, kind, size, color, width, align, alpha)
  theme.set(color, alpha)
  local back = 1 / theme.scale
  local font = theme.font(kind, size)
  if width then
    love.graphics.printf(text, font, x, y, width * theme.scale, align or "left", 0, back, back)
  else
    love.graphics.print(text, font, x, y, 0, back, back)
  end
end

return theme
