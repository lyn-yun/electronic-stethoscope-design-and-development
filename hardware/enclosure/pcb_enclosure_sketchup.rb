# frozen_string_literal: true

# Desktop enclosure for a 38 x 21 mm PCB.
# In SketchUp's Ruby Console run:
# load "C:/Users/哈哈csr/Desktop/pcb_enclosure_sketchup.rb"
#
# This script builds two closed solids directly: a bottom tray and a top lid.
# It deliberately avoids SketchUp push/pull cutouts, which are unreliable when
# created by script on an existing surface.

module PcbEnclosure
  extend self

  MAIN_PCB_X = 38.0
  MAIN_PCB_Y = 21.0
  MAIN_PCB_THICKNESS = 1.6

  OUTER_X = 50.0
  OUTER_Y = 33.0
  TRAY_HEIGHT = 16.0
  FLOOR = 2.0
  SIDE_WALL = 2.4
  FRONT_WALL = 1.2

  LID_WALL = 1.6
  # FDM slip-fit allowance: 0.6 mm on every side, 1.2 mm overall.
  LID_CLEARANCE = 0.60
  LID_SKIRT_HEIGHT = 6.0
  LID_THICKNESS = 2.0
  LID_DISPLAY_GAP = 10.0

  # Type-C on the X-min (front) edge of the 38 x 21 mm PCB.
  # In the current model Y-min is the physical right edge. The measured gap
  # from the physical left edge is 8.75 mm, placing the port toward the right.
  USB_NOMINAL_WIDTH = 8.34
  USB_NOMINAL_HEIGHT = 2.56
  USB_LEFT_OFFSET = 8.75
  USB_CENTER_Y = MAIN_PCB_Y - USB_LEFT_OFFSET - (USB_NOMINAL_WIDTH / 2.0)
  USB_RIGHT_OFFSET = MAIN_PCB_Y - USB_LEFT_OFFSET - USB_NOMINAL_WIDTH
  # The enclosure window adds generous insertion clearance on all sides.
  USB_WIDTH = 11.2
  USB_HEIGHT = 5.4
  USB_CORNER_RADIUS = 1.2
  USB_CORNER_SEGMENTS = 6
  USB_BOTTOM = 2.8
  USB_CONNECTOR_REACH = 2.5 # PCB edge to connector front. Measure this.
  USB_PROTRUSION = 0.8

  # The PCB has no confirmed mounting holes. Low guides locate its three free
  # edges; a 10 x 15 mm piece of thin VHB tape on the floor prevents lift-off.
  PCB_FRONT_X = USB_CONNECTOR_REACH - USB_PROTRUSION
  PCB_Y = (OUTER_Y - MAIN_PCB_Y) / 2.0
  GUIDE_CLEARANCE = 0.6
  GUIDE_THICKNESS = 0.8
  GUIDE_HEIGHT = 1.2

  def mm(value)
    value.mm
  end

  def point(x, y, z)
    Geom::Point3d.new(mm(x), mm(y), mm(z))
  end

  def axis_index(value, axis)
    axis == :x ? value.x : axis == :y ? value.y : value.z
  end

  def compact_grid(values)
    values.sort.each_with_object([]) do |value, grid|
      grid << value if grid.empty? || (value - grid.last).abs > 0.001
    end
  end

  # Creates a closed solid from occupied cells. Faces between adjacent solid
  # cells are omitted, so there are no overlapping internal walls.
  def build_cell_solid(entities, name, xs, ys, zs, &occupied)
    group = entities.add_group
    group.name = name
    xs = compact_grid(xs)
    ys = compact_grid(ys)
    zs = compact_grid(zs)
    solid = Array.new(xs.length - 1) do
      Array.new(ys.length - 1) { Array.new(zs.length - 1, false) }
    end

    (0...xs.length - 1).each do |xi|
      (0...ys.length - 1).each do |yi|
        (0...zs.length - 1).each do |zi|
          x = (xs[xi] + xs[xi + 1]) / 2.0
          y = (ys[yi] + ys[yi + 1]) / 2.0
          z = (zs[zi] + zs[zi + 1]) / 2.0
          solid[xi][yi][zi] = occupied.call(x, y, z)
        end
      end
    end

    directions = [
      [1, 0, 0, ->(x0, x1, y0, y1, z0, z1) { [point(x1, y0, z0), point(x1, y1, z0), point(x1, y1, z1), point(x1, y0, z1)] }],
      [-1, 0, 0, ->(x0, x1, y0, y1, z0, z1) { [point(x0, y0, z0), point(x0, y0, z1), point(x0, y1, z1), point(x0, y1, z0)] }],
      [0, 1, 0, ->(x0, x1, y0, y1, z0, z1) { [point(x0, y1, z0), point(x0, y1, z1), point(x1, y1, z1), point(x1, y1, z0)] }],
      [0, -1, 0, ->(x0, x1, y0, y1, z0, z1) { [point(x0, y0, z0), point(x1, y0, z0), point(x1, y0, z1), point(x0, y0, z1)] }],
      [0, 0, 1, ->(x0, x1, y0, y1, z0, z1) { [point(x0, y0, z1), point(x1, y0, z1), point(x1, y1, z1), point(x0, y1, z1)] }],
      [0, 0, -1, ->(x0, x1, y0, y1, z0, z1) { [point(x0, y0, z0), point(x0, y1, z0), point(x1, y1, z0), point(x1, y0, z0)] }]
    ]

    (0...xs.length - 1).each do |xi|
      (0...ys.length - 1).each do |yi|
        (0...zs.length - 1).each do |zi|
          next unless solid[xi][yi][zi]

          directions.each do |dx, dy, dz, vertices|
            nx = xi + dx
            ny = yi + dy
            nz = zi + dz
            neighbor_is_solid = nx.between?(0, xs.length - 2) &&
                                ny.between?(0, ys.length - 2) &&
                                nz.between?(0, zs.length - 2) &&
                                solid[nx][ny][nz]
            next if neighbor_is_solid

            group.entities.add_face(vertices.call(xs[xi], xs[xi + 1], ys[yi], ys[yi + 1], zs[zi], zs[zi + 1]))
          end
        end
      end
    end

    # Hide only coplanar grid divisions. Real edges at corners remain visible.
    group.entities.grep(Sketchup::Edge).each do |edge|
      faces = edge.faces
      next unless faces.length == 2
      next unless faces[0].normal.dot(faces[1].normal) > 0.999

      edge.soft = true
      edge.smooth = true
    end
    group
  end

  def add_port_corner_fill(entities, yz_points)
    face = entities.add_face(yz_points.map { |y, z| point(0, y, z) })
    raise 'Unable to create Type-C corner radius.' unless face

    distance = face.normal.x.positive? ? mm(FRONT_WALL) : -mm(FRONT_WALL)
    face.pushpull(distance)
  end

  def arc_points(center_y, center_z, radius, start_degrees, end_degrees)
    (1..USB_CORNER_SEGMENTS).map do |index|
      angle = start_degrees + ((end_degrees - start_degrees) * index / USB_CORNER_SEGMENTS.to_f)
      radians = angle * Math::PI / 180.0
      [center_y + (radius * Math.cos(radians)), center_z + (radius * Math.sin(radians))]
    end
  end

  # The cell model makes a rectangular opening. These four material inserts
  # turn that rectangle into a rounded R1.2 Type-C opening without altering
  # the outer enclosure or the PCB guides.
  def add_port_corner_radii(entities, y_min, y_max, z_min, z_max)
    radius = USB_CORNER_RADIUS
    add_port_corner_fill(
      entities,
      [[y_min, z_min], [y_min + radius, z_min]] +
        arc_points(y_min + radius, z_min + radius, radius, -90, -180)
    )
    add_port_corner_fill(
      entities,
      [[y_max, z_min], [y_max - radius, z_min]] +
        arc_points(y_max - radius, z_min + radius, radius, -90, 0)
    )
    add_port_corner_fill(
      entities,
      [[y_max, z_max], [y_max - radius, z_max]] +
        arc_points(y_max - radius, z_max - radius, radius, 90, 0)
    )
    add_port_corner_fill(
      entities,
      [[y_min, z_max], [y_min + radius, z_max]] +
        arc_points(y_min + radius, z_max - radius, radius, 90, 180)
    )
  end

  def build_tray(entities)
    usb_y_min = PCB_Y + USB_CENTER_Y - (USB_WIDTH / 2.0)
    usb_y_max = usb_y_min + USB_WIDTH
    usb_top = USB_BOTTOM + USB_HEIGHT
    pcb_x_max = PCB_FRONT_X + MAIN_PCB_X
    pcb_y_max = PCB_Y + MAIN_PCB_Y
    guide_x_min = PCB_FRONT_X + 2.0
    guide_x_max = pcb_x_max - 2.0
    left_guide_y_min = PCB_Y - GUIDE_CLEARANCE - GUIDE_THICKNESS
    left_guide_y_max = PCB_Y - GUIDE_CLEARANCE
    right_guide_y_min = pcb_y_max + GUIDE_CLEARANCE
    right_guide_y_max = right_guide_y_min + GUIDE_THICKNESS
    rear_guide_x_min = pcb_x_max + GUIDE_CLEARANCE
    rear_guide_x_max = rear_guide_x_min + GUIDE_THICKNESS
    rear_guide_y_min = PCB_Y + 2.0
    rear_guide_y_max = pcb_y_max - 2.0

    xs = [0, FRONT_WALL, guide_x_min, guide_x_max, rear_guide_x_min,
          rear_guide_x_max, OUTER_X - SIDE_WALL, OUTER_X]
    ys = [0, SIDE_WALL, left_guide_y_min, left_guide_y_max, PCB_Y,
          usb_y_min, usb_y_max, pcb_y_max, right_guide_y_min,
          right_guide_y_max, OUTER_Y - SIDE_WALL, OUTER_Y]
    zs = [0, FLOOR, FLOOR + GUIDE_HEIGHT, USB_BOTTOM, usb_top, TRAY_HEIGHT]

    tray = build_cell_solid(entities, 'Bottom tray - print this part', xs, ys, zs) do |x, y, z|
      next true if z < FLOOR

      outside_inner_cavity = x < FRONT_WALL || x >= OUTER_X - SIDE_WALL ||
                             y < SIDE_WALL || y >= OUTER_Y - SIDE_WALL
      type_c_window = x < FRONT_WALL && y >= usb_y_min && y < usb_y_max &&
                      z >= USB_BOTTOM && z < usb_top
      side_guides = z < FLOOR + GUIDE_HEIGHT && x >= guide_x_min && x < guide_x_max &&
                    ((y >= left_guide_y_min && y < left_guide_y_max) ||
                     (y >= right_guide_y_min && y < right_guide_y_max))
      rear_guide = z < FLOOR + GUIDE_HEIGHT && x >= rear_guide_x_min &&
                   x < rear_guide_x_max && y >= rear_guide_y_min && y < rear_guide_y_max
      (outside_inner_cavity && !type_c_window) || side_guides || rear_guide
    end
    add_port_corner_radii(tray.entities, usb_y_min, usb_y_max, USB_BOTTOM, usb_top)
    tray
  end

  def build_lid(entities)
    lid_x_min = -(LID_WALL + LID_CLEARANCE)
    lid_y_min = -(LID_WALL + LID_CLEARANCE)
    lid_x_max = OUTER_X + LID_WALL + LID_CLEARANCE
    lid_y_max = OUTER_Y + LID_WALL + LID_CLEARANCE
    inner_x_min = -LID_CLEARANCE
    inner_y_min = -LID_CLEARANCE
    inner_x_max = OUTER_X + LID_CLEARANCE
    inner_y_max = OUTER_Y + LID_CLEARANCE
    lid_z = TRAY_HEIGHT
    roof_z = lid_z + LID_SKIRT_HEIGHT
    lid_top = roof_z + LID_THICKNESS

    xs = [lid_x_min, inner_x_min, inner_x_max, lid_x_max]
    ys = [lid_y_min, inner_y_min, inner_y_max, lid_y_max]
    zs = [lid_z, roof_z, lid_top]

    lid = build_cell_solid(entities, 'Top lid - print this part', xs, ys, zs) do |x, y, z|
      z >= roof_z || x < inner_x_min || x >= inner_x_max ||
        y < inner_y_min || y >= inner_y_max
    end

    # Display the lid next to the tray, open side up. This is also its sensible
    # print orientation. Rotate it 180 degrees around X before final assembly.
    lid.transform!(Geom::Transformation.rotation(ORIGIN, X_AXIS, Math::PI))
    lid.transform!(Geom::Transformation.translation([
      mm(OUTER_X + LID_DISPLAY_GAP), mm(OUTER_Y), mm(lid_top)
    ]))
    lid
  end

  def build
    model = Sketchup.active_model
    entities = model.active_entities
    model.start_operation('Build two-piece PCB enclosure', true)

    old_models = entities.grep(Sketchup::Group).select do |group|
      group.name.start_with?('Desktop PCB enclosure')
    end
    entities.erase_entities(old_models) unless old_models.empty?

    assembly = entities.add_group
    assembly.name = 'Desktop PCB enclosure - 2 solid parts'
    build_tray(assembly.entities)
    build_lid(assembly.entities)

    model.commit_operation
    model.active_view.zoom(assembly)
    puts 'Built two solid parts: Bottom tray and Top lid.'
  rescue StandardError => error
    model.abort_operation
    raise error
  end
end

PcbEnclosure.build
