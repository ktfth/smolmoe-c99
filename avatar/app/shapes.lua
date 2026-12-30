-- Shaded pieces drawn in code: round solids, soft light, leaves and tapered strokes.
local shapes = {}

local function mix(a, b, t) return a + (b - a) * t end

-- A turned solid seen from the side (pot, lamp, can). profile: rows of
-- { y, half_width, shade }, top to bottom, centred on x = 0.
function shapes.turned(profile, color)
  local COLUMNS = 24
  local vertices, map = {}, {}
  for _, row in ipairs(profile) do
    for column = 0, COLUMNS do
      local u = column / COLUMNS
      local angle = (u - 0.5) * math.pi
      -- Light from the upper left, a dim edge and a little bounce on the right.
      local lit = 0.50 + 0.52 * math.max(0, math.cos(angle + 0.62)) + 0.10 * math.max(0, math.sin(angle)) ^ 6
      local shine = 0.26 * math.exp(-((u - 0.27) / 0.07) ^ 2)
      local k = lit * (row[3] or 1)
      vertices[#vertices + 1] = {
        math.sin(angle) * row[2], row[1], 0, 0, math.min(1, color[1] * k + shine * 0.8), math.min(1, color[2] * k + shine * 0.7),
        math.min(1, color[3] * k + shine * 0.55), 1,
      }
    end
  end
  local stride = COLUMNS + 1
  for row = 0, #profile - 2 do
    for column = 1, COLUMNS do
      local a = row * stride + column
      for _, index in ipairs({ a, a + 1, a + stride, a + 1, a + stride + 1, a + stride }) do map[#map + 1] = index end
    end
  end
  local mesh = love.graphics.newMesh(vertices, "triangles", "static")
  mesh:setVertexMap(map)
  return mesh
end

-- A round spot fading to nothing: glows, shadows and haze.
local spot
function shapes.spot(x, y, rx, ry)
  if not spot then
    local SIZE = 128
    local data = love.image.newImageData(SIZE, SIZE)
    data:mapPixel(function(px, py)
      local dx, dy = (px + 0.5) / SIZE * 2 - 1, (py + 0.5) / SIZE * 2 - 1
      local d = math.max(0, 1 - math.sqrt(dx * dx + dy * dy))
      return 1, 1, 1, d * d * (3 - 2 * d)
    end)
    spot = love.graphics.newImage(data)
  end
  love.graphics.draw(spot, x, y, 0, rx / 64, ry / 64, 64, 64)
end

-- A four-cornered gradient: { x, y, {r,g,b,a} } clockwise.
function shapes.quad(corners)
  local vertices = {}
  for i, c in ipairs(corners) do vertices[i] = { c[1], c[2], 0, 0, c[3][1], c[3][2], c[3][3], c[3][4] or 1 } end
  return love.graphics.newMesh(vertices, "fan", "static")
end

-- A stroke along a curve, thinning from w0 to w1.
function shapes.taper(points, w0, w1)
  local count = #points / 2
  local left, right = {}, {}
  for i = 1, count do
    local a, b = math.max(1, i - 1), math.min(count, i + 1)
    local dx, dy = points[b * 2 - 1] - points[a * 2 - 1], points[b * 2] - points[a * 2]
    local length = math.max(1e-6, math.sqrt(dx * dx + dy * dy))
    local half = mix(w0, w1, (i - 1) / (count - 1)) / 2
    local nx, ny = -dy / length * half, dx / length * half
    left[i], right[i] = { points[i * 2 - 1] + nx, points[i * 2] + ny }, { points[i * 2 - 1] - nx, points[i * 2] - ny }
  end
  for i = 1, count - 1 do
    love.graphics.polygon("fill", left[i][1], left[i][2], left[i + 1][1], left[i + 1][2], right[i + 1][1], right[i + 1][2],
      right[i][1], right[i][2])
  end
  love.graphics.circle("fill", points[1], points[2], w0 / 2)
  love.graphics.circle("fill", points[count * 2 - 1], points[count * 2], w1 / 2)
end

-- A leaf from (0, 0) along +x, one unit long, lit above the midrib.
local leaf
function shapes.leaf(x, y, angle, length, width)
  if not leaf then
    local STEPS = 18
    local vertices, map = {}, {}
    local function add(px, py, r, g, b) vertices[#vertices + 1] = { px, py, 0, 0, r, g, b, 1 } end
    for i = 0, STEPS do
      local t = i / STEPS
      local half = math.sin(math.pi * t ^ 0.72) ^ 0.9 * 0.5
      local lift = -0.10 * math.sin(math.pi * t)
      local k = 0.86 + 0.22 * t
      add(t, lift - half, 0.62 * k, 0.86 * k, 0.34 * k)
      add(t, lift, 0.47 * k, 0.74 * k, 0.27 * k)
      add(t, lift, 0.30 * k, 0.58 * k, 0.24 * k)
      add(t, lift + half, 0.22 * k, 0.47 * k, 0.22 * k)
    end
    for i = 0, STEPS - 1 do
      for side = 0, 2, 2 do
        local a = i * 4 + side + 1
        for _, index in ipairs({ a, a + 1, a + 4, a + 1, a + 5, a + 4 }) do map[#map + 1] = index end
      end
    end
    leaf = love.graphics.newMesh(vertices, "triangles", "static")
    leaf:setVertexMap(map)
  end
  love.graphics.draw(leaf, x, y, angle, length, width)
end

function shapes.bezier(...)
  return love.math.newBezierCurve(...):render(4)
end

return shapes
