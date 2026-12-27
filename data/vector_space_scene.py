# VectorScene and LinearTransformationScene (manim/scene/vector_space_scene.py, 0.22.1) for a script that is run on the way
# in: ManimCpp's own runner (src/model/py_run.cpp) and tools/flatten_manim.py both execute this text, so a scene of these
# classes becomes a plain Scene with planes, vectors and transforms. Written with what the runner knows; the methods that
# raise in Manim 0.22.1 raise here. Every name of Manim is there without an import.


def _numbers(point):
    return np.array([float(x) for x in point])


def _made(vector):  # a vector given as coordinates; anything else is an Arrow already
    return not isinstance(vector, (list, tuple, np.ndarray))


def _update(target, other):  # update_dict_recursively
    for key, value in other.items():
        if key in target and isinstance(target[key], dict) and isinstance(value, dict):
            _update(target[key], value)
        else:
            target[key] = value


class VectorScene(Scene):
    def __init__(self, basis_vector_stroke_width=6.0, **kwargs):
        super().__init__(**kwargs)
        self.basis_vector_stroke_width = basis_vector_stroke_width

    def add_plane(self, animate=False, **kwargs):
        plane = NumberPlane(**kwargs)
        if animate:
            self.play(Create(plane, lag_ratio=0.5))
        self.add(plane)
        return plane

    def add_axes(self, animate=False, color=WHITE):
        axes = Axes(color=color, axis_config={"unit_size": 1})
        if animate:
            self.play(Create(axes))
        self.add(axes)
        return axes

    def lock_in_faded_grid(self, dimness=0.7, axes_dimness=0.5):
        raise TypeError("CairoRenderer.update_frame() missing 1 required positional argument: 'scene'")

    def get_vector(self, numerical_vector, **kwargs):
        return Arrow(self.plane.coords_to_point(0, 0), self.plane.coords_to_point(*numerical_vector[:2]), buff=0, **kwargs)

    def add_vector(self, vector, color=PURE_YELLOW, animate=True, **kwargs):
        if not _made(vector):
            vector = Vector(np.asarray(vector), color=color, **kwargs)
        if animate:
            self.play(GrowArrow(vector))
        self.add(vector)
        return vector

    def write_vector_coordinates(self, vector, **kwargs):
        coords = vector.coordinate_label(**kwargs)
        self.play(Write(coords))
        return coords

    def get_basis_vectors(self, i_hat_color=GREEN_C, j_hat_color=RED_C):
        return VGroup(
            Vector([1, 0], color=i_hat_color, stroke_width=self.basis_vector_stroke_width),
            Vector([0, 1], color=j_hat_color, stroke_width=self.basis_vector_stroke_width),
        )

    def get_basis_vector_labels(self, **kwargs):
        i_hat, j_hat = self.get_basis_vectors()
        return VGroup(
            self.get_vector_label(i_hat, "\\hat{\\imath}", color=GREEN_C, label_scale_factor=1, **kwargs),
            self.get_vector_label(j_hat, "\\hat{\\jmath}", color=RED_C, label_scale_factor=1, **kwargs),
        )

    def get_vector_label(self, vector, label, at_tip=False, direction="left", rotate=False, color=None, label_scale_factor=0.8):
        if isinstance(label, str):
            if len(label) == 1:
                label = "\\vec{\\textbf{" + label + "}}"
            label = MathTex(label)
            label.set_color(vector.get_color() if color is None else color)
        label.scale(label_scale_factor)
        label.add_background_rectangle()
        start = _numbers(vector.get_start())
        end = _numbers(vector.get_end())
        vect = end - start
        if at_tip:
            label.next_to(end, vect / np.linalg.norm(vect), buff=SMALL_BUFF)
        else:
            angle = angle_of_vector(vect)
            if not rotate:
                label.rotate(-angle, about_point=ORIGIN)
            if direction == "left":
                label.shift(-label.get_bottom() + 0.1 * UP)
            else:
                label.shift(-label.get_top() + 0.1 * DOWN)
            label.rotate(angle, about_point=ORIGIN)
            label.shift(vect / 2)
        return label

    def label_vector(self, vector, label, animate=True, **kwargs):
        mathtex_label = self.get_vector_label(vector, label, **kwargs)
        if animate:
            self.play(Write(mathtex_label, run_time=1))
        self.add(mathtex_label)
        return mathtex_label

    def position_x_coordinate(self, x_coord, x_line, vector):
        x_coord.next_to(x_line, -np.sign(vector[1]) * UP)
        x_coord.set_color(GREEN_C)
        return x_coord

    def position_y_coordinate(self, y_coord, y_line, vector):
        y_coord.next_to(y_line, np.sign(vector[0]) * RIGHT)
        y_coord.set_color(RED_C)
        return y_coord

    def coords_to_vector(self, vector, coords_start=2 * RIGHT + 2 * UP, clean_up=True):
        raise TypeError("'int' object is not iterable")  # Matrix(vector) wants rows, Vector(vector) numbers

    def vector_to_coords(self, vector, integer_labels=True, clean_up=True):
        starting_mobjects = list(self.mobjects)
        show_creation = False
        if _made(vector):
            arrow = vector
            vector = _numbers(arrow.get_end())[:2]
        else:
            arrow = Vector(vector)
            show_creation = True
        array = arrow.coordinate_label(integer_labels=integer_labels)
        x_line = Line(ORIGIN, vector[0] * RIGHT)
        y_line = Line(x_line.get_end(), arrow.get_end())
        x_line.set_color(GREEN_C)
        y_line.set_color(RED_C)
        entries = array.get_entries()
        x_coord = entries[0]
        y_coord = entries[1]
        x_coord_start = self.position_x_coordinate(x_coord.copy(), x_line, vector)
        y_coord_start = self.position_y_coordinate(y_coord.copy(), y_line, vector)
        brackets = array.get_brackets()
        if show_creation:
            self.play(Create(arrow))
        self.play(Create(x_line), Write(x_coord_start), run_time=1)
        self.play(Create(y_line), Write(y_coord_start), run_time=1)
        self.wait()
        self.play(
            Transform(x_coord_start, x_coord, lag_ratio=0),
            Transform(y_coord_start, y_coord, lag_ratio=0),
            Write(brackets, run_time=1),
        )
        self.wait()
        self.remove(x_coord_start, y_coord_start, brackets)
        self.add(array)
        if clean_up:
            self.clear()
            self.add(*starting_mobjects)
        return array, x_line, y_line

    def show_ghost_movement(self, vector):
        raise TypeError("VMobject.__init__() takes from 1 to 20 positional arguments")


class LinearTransformationScene(VectorScene):
    def __init__(self, include_background_plane=True, include_foreground_plane=True, background_plane_kwargs=None,
                 foreground_plane_kwargs=None, show_coordinates=False, show_basis_vectors=True, basis_vector_stroke_width=6,
                 i_hat_color=GREEN_C, j_hat_color=RED_C, leave_ghost_vectors=False, **kwargs):
        super().__init__(**kwargs)
        self._ready = False
        self.include_background_plane = include_background_plane
        self.include_foreground_plane = include_foreground_plane
        self.show_coordinates = show_coordinates
        self.show_basis_vectors = show_basis_vectors
        self.basis_vector_stroke_width = basis_vector_stroke_width
        self.i_hat_color = ManimColor(i_hat_color)
        self.j_hat_color = ManimColor(j_hat_color)
        self.leave_ghost_vectors = leave_ghost_vectors
        self.background_plane_kwargs = {
            "color": GREY,
            "axis_config": {"color": GREY},
            "background_line_style": {"stroke_color": GREY, "stroke_width": 1},
        }
        self.ghost_vectors = VGroup()
        self.foreground_plane_kwargs = {
            "x_range": [-config.frame_width, config.frame_width, 1.0],
            "y_range": [-config.frame_width, config.frame_width, 1.0],
            "faded_line_ratio": 1,
        }
        self.update_default_configs(
            (self.foreground_plane_kwargs, self.background_plane_kwargs),
            (foreground_plane_kwargs, background_plane_kwargs),
        )

    @staticmethod
    def update_default_configs(default_configs, passed_configs):
        for default_config, passed_config in zip(default_configs, passed_configs):
            if passed_config is not None:
                _update(default_config, passed_config)

    def setup(self):
        if self._ready:
            return
        self._ready = True
        self.background_mobjects = []
        self.foreground_mobjects = []
        self.transformable_mobjects = []
        self.moving_vectors = []
        self.transformable_labels = []
        self.moving_mobjects = []
        self._from_play = []  # (moving_mobjects is Scene's own list too: a play fills it, see moved() in py_run.cpp)
        self._label_info = []  # of every transformable label: the vector, the text afterwards, the keywords
        self._with_target = []  # the mobjects whose target is not None
        self.background_plane = NumberPlane(**self.background_plane_kwargs)
        if self.show_coordinates:
            self.background_plane.add_coordinates()
        if self.include_background_plane:
            self.add_background_mobject(self.background_plane)
        if self.include_foreground_plane:
            self.plane = NumberPlane(**self.foreground_plane_kwargs)
            self.add_transformable_mobject(self.plane)
        if self.show_basis_vectors:
            self.basis_vectors = self.get_basis_vectors(i_hat_color=self.i_hat_color, j_hat_color=self.j_hat_color)
            self.moving_vectors += list(self.basis_vectors)
            self.i_hat, self.j_hat = self.basis_vectors
            self.add(self.basis_vectors)

    def add_special_mobjects(self, mob_list, *mobs_to_add):
        for mobject in mobs_to_add:
            if mobject not in mob_list:
                mob_list.append(mobject)
                self.add(mobject)

    def add_background_mobject(self, *mobjects):
        self.add_special_mobjects(self.background_mobjects, *mobjects)

    def add_foreground_mobject(self, *mobjects):  # self.foreground_mobjects is the list Scene.add keeps in front, too
        for mobject in mobjects:
            if mobject not in self.foreground_mobjects:
                self.foreground_mobjects.append(mobject)
                self.add_foreground_mobjects(mobject)

    def add_transformable_mobject(self, *mobjects):
        self.add_special_mobjects(self.transformable_mobjects, *mobjects)

    def add_moving_mobject(self, mobject, target_mobject=None):
        if target_mobject is not None:
            self._aim(mobject, target_mobject)
        elif mobject in self._with_target:
            self._with_target.remove(mobject)
        self.add_special_mobjects(self.moving_mobjects, mobject)

    def get_ghost_vectors(self):
        return self.ghost_vectors

    def get_unit_square(self, color=PURE_YELLOW, opacity=0.3, stroke_width=3):
        square = self.square = Rectangle(
            color=color,
            width=float(self.plane.get_x_unit_size()),
            height=float(self.plane.get_y_unit_size()),
            stroke_color=color,
            stroke_width=stroke_width,
            fill_color=color,
            fill_opacity=opacity,
        )
        square.move_to(self.plane.coords_to_point(0, 0), DL)
        return square

    def add_unit_square(self, animate=False, **kwargs):
        square = self.get_unit_square(**kwargs)
        if animate:
            self.play(DrawBorderThenFill(square), Animation(Group(*self.moving_vectors)))
        self.add_transformable_mobject(square)
        if self.moving_vectors:
            self.bring_to_front(*self.moving_vectors)
        self.square = square
        return self

    def add_vector(self, vector, color=PURE_YELLOW, animate=False, **kwargs):
        vector = super().add_vector(vector, color=color, animate=animate, **kwargs)
        self.moving_vectors.append(vector)
        return vector

    def write_vector_coordinates(self, vector, **kwargs):
        coords = super().write_vector_coordinates(vector, **kwargs)
        self.add_foreground_mobject(coords)
        return coords

    def add_transformable_label(self, vector, label, transformation_name="L", new_label=None, **kwargs):
        text = label if isinstance(label, str) else label.get_tex_string()
        if isinstance(label, str) and len(label) == 1:
            text = "\\vec{\\textbf{" + label + "}}"
        label_mob = self.label_vector(vector, label, **kwargs)
        if not new_label:
            if not isinstance(transformation_name, str):
                transformation_name = str(transformation_name)
            new_label = transformation_name + "(" + text + ")"
        if "animate" in kwargs:
            kwargs.pop("animate")
        self.transformable_labels.append(label_mob)
        self._label_info.append((vector, new_label, kwargs))
        return label_mob

    def add_title(self, title, scale_factor=1.5, animate=False):
        if isinstance(title, str):
            title = Tex(title).scale(scale_factor)
        title.to_edge(UP)
        title.add_background_rectangle()
        if animate:
            self.play(Write(title))
        self.add_foreground_mobject(title)
        self.title = title
        return self

    def get_matrix_transformation(self, matrix):
        return self.get_transposed_matrix_transformation(np.array(matrix).T)

    def get_transposed_matrix_transformation(self, transposed_matrix):
        transposed_matrix = np.array(transposed_matrix)
        if transposed_matrix.shape == (2, 2):
            new_matrix = np.identity(3)
            new_matrix[:2, :2] = transposed_matrix
            transposed_matrix = new_matrix
        elif transposed_matrix.shape != (3, 3):
            raise ValueError("Matrix has bad dimensions")

        def transformed(point):
            return np.dot(point, transposed_matrix)

        return transformed

    def _aim(self, mobject, target):
        mobject.target = target
        if mobject not in self._with_target:
            self._with_target.append(mobject)

    def get_piece_movement(self, pieces):
        v_pieces = [piece for piece in pieces if not isinstance(piece, (ImageMobject, Group))]
        start = VGroup(*v_pieces)
        target = VGroup(*[mob.target for mob in v_pieces])
        if self.leave_ghost_vectors and v_pieces:
            self.ghost_vectors.add(start.copy().fade(0.7))
            self.add(self.ghost_vectors[-1])
        return Transform(start, target, lag_ratio=0)

    def get_moving_mobject_movement(self, func):
        # (what a play put on the list goes by its members one by one, which raises in Manim when there are any)
        moving = [m for m in self.moving_mobjects if m not in self._from_play or len(m.get_family()) == 1]
        for m in moving:
            if m not in self._with_target:
                m.target = m.copy()
                self._with_target.append(m)
            m.target.move_to(func(_numbers(m.get_center())))
        return self.get_piece_movement(moving)

    def get_vector_movement(self, func):
        for v in self.moving_vectors:
            end = func(_numbers(v.get_end()))
            self._aim(v, Vector(end, color=v.get_color()))
            norm = float(np.linalg.norm(end))
            if norm < 0.1:
                v.target.get_tip().scale(norm)
        return self.get_piece_movement(self.moving_vectors)

    def get_transformable_label_movement(self):
        for label, info in zip(self.transformable_labels, self._label_info):
            vector, target_text, kwargs = info
            self._aim(label, self.get_vector_label(vector.target, target_text, **kwargs))
        return self.get_piece_movement(self.transformable_labels)

    def apply_matrix(self, matrix, **kwargs):
        self.apply_transposed_matrix(np.array(matrix).T, **kwargs)

    def apply_inverse(self, matrix, **kwargs):
        self.apply_matrix(np.linalg.inv(matrix), **kwargs)

    def apply_transposed_matrix(self, transposed_matrix, **kwargs):
        func = self.get_transposed_matrix_transformation(transposed_matrix)
        if "path_arc" not in kwargs:
            kwargs["path_arc"] = np.mean([angle_of_vector(func(RIGHT)), angle_of_vector(func(UP)) - np.pi / 2])
        self.apply_function(func, **kwargs)

    def apply_inverse_transpose(self, t_matrix, **kwargs):
        t_inv = np.linalg.inv(np.array(t_matrix).T).T
        self.apply_transposed_matrix(t_inv, **kwargs)

    def apply_nonlinear_transformation(self, function, **kwargs):
        self.plane.prepare_for_nonlinear_transform()
        self.apply_function(function, **kwargs)

    def apply_function(self, function, added_anims=[], **kwargs):
        if "run_time" not in kwargs:
            kwargs["run_time"] = 3
        anims = (
            [ApplyPointwiseFunction(function, t_mob) for t_mob in self.transformable_mobjects]
            + [
                self.get_vector_movement(function),
                self.get_transformable_label_movement(),
                self.get_moving_mobject_movement(function),
            ]
            + [Animation(f_mob) for f_mob in self.foreground_mobjects]
            + list(added_anims)
        )
        self.play(*anims, **kwargs)
