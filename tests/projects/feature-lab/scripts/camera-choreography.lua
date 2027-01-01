-- The gallery moves the parent of the inherited Camera. The Camera must keep its place in the world.
local function resolve_gallery()
  assert(noveltea.stage_presentation.set_node_transform('court', 'crane', {position = {x = 1.5, y = 0, z = -2}}))
end

return {
  resolve_gallery = resolve_gallery,
}
