# The functions of manim.utils that compute (space_ops, bezier, paths, simple_functions, iterables, rate_functions), after Manim
# Community 0.22.1 (MIT licence). Read by the runner (src/model/py_run.cpp) when a script calls one of them, and by
# tools/flatten_manim.py. Written with what the runner knows: no imports, `np` and `math` are there.


# ---------------------------------------------------------------- space_ops
def quaternion_mult(*quats):
    if len(quats) == 0:
        return [1, 0, 0, 0]
    result = quats[0]
    for next_quat in quats[1:]:
        w1, x1, y1, z1 = result
        w2, x2, y2, z2 = next_quat
        result = [w1 * w2 - x1 * x2 - y1 * y2 - z1 * z2, w1 * x2 + x1 * w2 + y1 * z2 - z1 * y2,
                  w1 * y2 + y1 * w2 + z1 * x2 - x1 * z2, w1 * z2 + z1 * w2 + x1 * y2 - y1 * x2]
    return result


def quaternion_from_angle_axis(angle, axis, axis_normalized=False):
    if not axis_normalized:
        axis = normalize(axis)
    return [np.cos(angle / 2), *(np.sin(angle / 2) * np.asarray(axis))]


def angle_axis_from_quaternion(quaternion):
    axis = normalize(quaternion[1:], fall_back=np.array([1, 0, 0]))
    angle = 2 * np.arccos(quaternion[0])
    if angle > math.pi:
        angle = 2 * math.pi - angle
        axis = -axis
    return angle, axis


def quaternion_conjugate(quaternion):
    result = np.array(quaternion)
    result[1:] *= -1
    return result


def rotate_vector(vector, angle, axis=(0.0, 0.0, 1.0)):
    vector = np.array([float(x) for x in vector])
    if len(vector) > 3:
        raise ValueError("Vector must have the correct dimensions.")
    if len(vector) == 2:
        vector = np.append(vector, 0)
    return rotation_matrix(angle, axis) @ vector


def thick_diagonal(dim, thickness=2):
    return np.array([[1 if abs(i - j) < thickness else 0 for j in range(dim)] for i in range(dim)])


def rotation_matrix(angle, axis, homogeneous=False):
    # R = inv(z_to_vector(axis)) turned about z: Rodrigues' formula
    x, y, z = normalize(axis)
    c, s = math.cos(angle), math.sin(angle)
    if x == 0 and y == 0 and z == 0:
        c, s = 1, 0
    k = 1 - c
    m = [[c + x * x * k, x * y * k - z * s, x * z * k + y * s],
         [y * x * k + z * s, c + y * y * k, y * z * k - x * s],
         [z * x * k - y * s, z * y * k + x * s, c + z * z * k]]
    if homogeneous:
        return np.array([[*m[0], 0], [*m[1], 0], [*m[2], 0], [0, 0, 0, 1]])
    return np.array(m)


def rotation_about_z(angle):
    c, s = math.cos(angle), math.sin(angle)
    return np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])


def z_to_vector(vector):
    axis_z = normalize(vector)
    axis_y = normalize(cross(axis_z, [1, 0, 0]))
    axis_x = cross(axis_y, axis_z)
    if np.linalg.norm(axis_y) == 0:
        axis_x = normalize(cross([0, 1, 0], axis_z))
        axis_y = -cross(axis_x, axis_z)
    return np.array([axis_x, axis_y, axis_z]).T


def angle_of_vector(vector):
    if isinstance(vector, np.ndarray) and len(vector.shape) > 1:
        if vector.shape[0] < 2:
            raise ValueError("Vector must have the correct dimensions. (2, n)")
        return np.arctan2(vector[1], vector[0])
    return math.atan2(vector[1], vector[0])


def angle_between_vectors(v1, v2):
    return 2 * np.arctan2(np.linalg.norm(normalize(v1) - normalize(v2)), np.linalg.norm(normalize(v1) + normalize(v2)))


def normalize(vect, fall_back=None):
    vect = np.array([float(x) for x in vect])
    norm = np.linalg.norm(vect)
    if norm > 0:
        return vect / norm
    return np.zeros(len(vect)) if fall_back is None else fall_back


def get_unit_normal(v1, v2, tol=1e-6):
    v1, v2 = np.array([float(x) for x in v1]), np.array([float(x) for x in v2])
    down = np.array([0.0, -1.0, 0.0])
    div1, div2 = max(np.abs(v1)), max(np.abs(v2))
    if div1 == 0.0:
        if div2 == 0.0:
            return down
        u = v2 / div2
    elif div2 == 0.0:
        u = v1 / div1
    else:
        u = v1 / div1
        cp = cross(u, v2 / div2)
        cp_norm = math.sqrt(norm_squared(cp))
        if cp_norm > tol:
            return cp / cp_norm
    if abs(u[0]) < tol and abs(u[1]) < tol:
        return down
    cp = np.array([-u[0] * u[2], -u[1] * u[2], u[0] * u[0] + u[1] * u[1]])
    return cp / math.sqrt(norm_squared(cp))


def compass_directions(n=4, start_vect=(1.0, 0.0, 0.0)):
    return np.array([rotate_vector(start_vect, k * (2 * math.pi / n)) for k in range(n)])


def regular_vertices(n, *, radius=1, start_angle=None):
    if start_angle is None:
        start_angle = 0 if n % 2 == 0 else math.pi / 2
    return compass_directions(n, rotate_vector([radius, 0, 0], start_angle)), start_angle


def complex_to_R3(complex_num):
    return np.array((complex_num.real, complex_num.imag, 0))


def R3_to_complex(point):
    return complex(*point[:2])


def complex_func_to_R3_func(complex_func):
    def result(p):
        return complex_to_R3(complex_func(R3_to_complex(p)))
    return result


def center_of_mass(points):
    return np.mean(np.array(points, dtype=float), axis=0)


def midpoint(point1, point2):
    return center_of_mass([point1, point2])


def line_intersection(line1, line2):
    (x1, y1, z1), (x2, y2, z2) = line1
    (x3, y3, z3), (x4, y4, z4) = line2
    if z1 or z2 or z3 or z4:
        raise ValueError("Coords must be in the xy-plane.")
    x, y, z = cross(cross([x1, y1, 1], [x2, y2, 1]), cross([x3, y3, 1], [x4, y4, 1]))
    if z == 0:
        raise ValueError("The lines are parallel, there is no unique intersection point.")
    return np.array([x / z, y / z, 0])


def find_intersection(p0s, v0s, p1s, v1s, threshold=1e-5):
    result = []
    for p0, v0, p1, v1 in zip(p0s, v0s, p1s, v1s):
        p0, v0, p1, v1 = np.asarray(p0), np.asarray(v0), np.asarray(p1), np.asarray(v1)
        normal = cross(v1, cross(v0, v1))
        denom = max(np.dot(v0, normal), threshold)
        result.append(p0 + np.dot(p1 - p0, normal) / denom * v0)
    return result


def get_winding_number(points):
    total_angle = 0
    for p1, p2 in adjacent_pairs(points):
        d_angle = angle_of_vector(p2) - angle_of_vector(p1)
        total_angle += ((d_angle + math.pi) % (2 * math.pi)) - math.pi
    return total_angle / (2 * math.pi)


def shoelace(x_y):
    return np.trapezoid(x_y[:, 1], x_y[:, 0])


def shoelace_direction(x_y):
    return "CW" if shoelace(x_y) > 0 else "CCW"


def cross2d(a, b):
    if len(a.shape) == 2:
        return a[:, 0] * b[:, 1] - a[:, 1] * b[:, 0]
    return a[0] * b[1] - b[0] * a[1]


def cartesian_to_spherical(vec):
    r = np.linalg.norm(vec)
    if r == 0:
        return np.zeros(3)
    return np.array([r, np.arctan2(vec[1], vec[0]), np.arccos(vec[2] / r)])


def spherical_to_cartesian(spherical):
    r, theta, phi = spherical
    return np.array([r * np.cos(theta) * np.sin(phi), r * np.sin(theta) * np.sin(phi), r * np.cos(phi)])


def perpendicular_bisector(line, norm_vector=(0.0, 0.0, 1.0)):
    p1, p2 = np.asarray(line[0]), np.asarray(line[1])
    direction = cross(p1 - p2, norm_vector)
    m = midpoint(p1, p2)
    return [m + direction, m - direction]


# ---------------------------------------------------------------- bezier
def bezier(points):
    P = np.asarray(points)
    degree = len(P) - 1

    def zero_bezier(t):
        return P[0] * 1.0

    def linear_bezier(t):
        return P[0] + t * (P[1] - P[0])

    def quadratic_bezier(t):
        return (1 - t) * (1 - t) * P[0] + 2 * t * (1 - t) * P[1] + t * t * P[2]

    def cubic_bezier(t):
        return (1 - t) ** 3 * P[0] + 3 * t * (1 - t) ** 2 * P[1] + 3 * t ** 2 * (1 - t) * P[2] + t ** 3 * P[3]

    def nth_grade_bezier(t):
        if isinstance(t, np.ndarray):
            return np.array([nth_grade_bezier(float(x)) for x in t.reshape(-1)])
        B = np.array(P, dtype=float)
        for i in range(degree):
            B[:degree - i] = B[:degree - i] + t * (B[1:degree - i + 1] - B[:degree - i])
        return B[0]

    return [zero_bezier, linear_bezier, quadratic_bezier, cubic_bezier, nth_grade_bezier][min(degree, 4)]


def partial_bezier_points(points, a, b):
    arr = np.array(points, dtype=float)
    N = len(arr)
    if a == 1:
        arr[:] = np.array(arr[-1])
        return arr
    if b == 0:
        arr[:] = np.array(arr[0])
        return arr
    if N == 1:
        return arr
    if a != 0:
        for i in range(1, N):
            arr[:N - i] = arr[:N - i] + a * (arr[1:N - i + 1] - arr[:N - i])
    if b != 1:
        mu = (1 - b) / (1 - a)
        for i in range(1, N):
            arr[i:] = arr[i:] + mu * (arr[i - 1:-1] - arr[i:])
    return arr


def split_bezier(points, t):
    right = np.array(points, dtype=float)
    N = len(right)
    left = [np.array(right[0])]
    for i in range(1, N):
        right[:N - i] = right[:N - i] + t * (right[1:N - i + 1] - right[:N - i])
        left.append(np.array(right[0]))
    return np.concatenate([np.array(left), right])


def subdivide_bezier(points, n_divisions):
    points = np.asarray(points)
    if n_divisions == 1:
        return points
    return np.concatenate([partial_bezier_points(points, i / n_divisions, (i + 1) / n_divisions) for i in range(n_divisions)])


def bezier_remap(bezier_tuples, new_number_of_curves):
    bezier_tuples = np.asarray(bezier_tuples)
    n = len(bezier_tuples)
    factors = [0] * n
    for k in range(new_number_of_curves):
        factors[k * n // new_number_of_curves] += 1
    size = bezier_tuples.shape[1]
    out = []
    for curve, f in zip(bezier_tuples, factors):
        if f:
            pieces = subdivide_bezier(curve, f)
            out += [pieces[size * k:size * (k + 1)] for k in range(f)]
    return np.array(out)


def interpolate(start, end, alpha):
    return (1 - alpha) * start + alpha * end


def integer_interpolate(start, end, alpha):
    if alpha >= 1:
        return (int(end - 1), 1.0)
    if alpha <= 0:
        return (int(start), 0)
    return (int(interpolate(start, end, alpha)), ((end - start) * alpha) % 1)


def mid(start, end):
    return (start + end) / 2.0


def inverse_interpolate(start, end, value):
    return np.divide(value - start, end - start)


def match_interpolate(new_start, new_end, old_start, old_end, old_value):
    return interpolate(new_start, new_end, inverse_interpolate(old_start, old_end, old_value))


def get_smooth_cubic_bezier_handle_points(anchors):
    A = np.array(anchors, dtype=float)
    N = len(A) - 1
    dim = A.shape[1]
    if N == 0:
        return np.zeros((0, dim)), np.zeros((0, dim))
    if N == 1:
        return interpolate(A[0], A[1], 1 / 3), interpolate(A[0], A[1], 2 / 3)
    H2 = np.zeros((N, dim))
    if is_closed(A):
        # a cyclic system (4 on the diagonal, 1 beside it), solved as in Manim (Sherman-Morrison)
        cp, up = [1 / 3], [1 / 3]
        for i in range(1, N - 1):
            cp.append(1 / (4 - cp[i - 1]))
            up.append(-cp[i] * up[i - 1])
        last = 1 / (3 - cp[N - 2])
        q = [0.0] * N
        q[N - 1] = last * (1 - up[N - 2])
        for i in range(N - 2, -1, -1):
            q[i] = up[i] - cp[i] * q[i + 1]
        aux = 4 * A[:N] + 2 * A[1:]
        Y = np.zeros((N, dim))
        Y[0] = aux[0] / 3
        for i in range(1, N - 1):
            Y[i] = cp[i] * (aux[i] - Y[i - 1])
        Y[N - 1] = last * (aux[N - 1] - Y[N - 2])
        for i in range(N - 2, -1, -1):
            Y[i] = Y[i] - cp[i] * Y[i + 1]
        both = (Y[0] + Y[N - 1]) / (1 + q[0] + q[N - 1])
        H1 = np.array([Y[i] - q[i] * both for i in range(N)])
        H2[:N - 1] = 2 * A[1:N] - H1[1:N]
        H2[N - 1] = 2 * A[N] - H1[0]
        return H1, H2
    cp = [0.5]
    for i in range(1, N - 1):
        cp.append(1 / (4 - cp[i - 1]))
    H1 = np.zeros((N, dim))
    H1[0] = 0.5 * A[0] + A[1]
    for i in range(1, N - 1):
        H1[i] = cp[i] * (4 * A[i] + 2 * A[i + 1] - H1[i - 1])
    H1[N - 1] = (8 * A[N - 1] + A[N] - 2 * H1[N - 2]) / (7 - 2 * cp[N - 2])
    for i in range(N - 2, -1, -1):
        H1[i] = H1[i] - cp[i] * H1[i + 1]
    H2[:N - 1] = 2 * A[1:N] - H1[1:N]
    H2[N - 1] = 0.5 * (A[N] + H1[N - 1])
    return H1, H2


def proportions_along_bezier_curve_for_point(point, control_points, round_to=1e-6):
    if len(point) != len(control_points[0]):
        raise ValueError(f"Point {point} and Control Points {control_points} have different shapes.")
    n = len(control_points) - 1
    digits = int(np.log10(1 / round_to))
    found = None
    for dim, coord in enumerate(point):
        c = [float(p[dim]) for p in control_points]
        # the coordinate along the curve minus the point's, as a polynomial in t (the constant term first)
        terms = [math.comb(n, k) * sum((-1) ** (k - j) * math.comb(k, j) * c[j] for j in range(k + 1)) for k in range(n + 1)]
        terms[0] -= coord
        if all(t == 0 for t in terms):
            continue
        roots = [round(r, digits) for r in _roots_in_unit_interval(terms)]
        roots = [r for r in roots if 0 <= r <= 1]
        found = roots if found is None else [r for r in found if r in roots]
    if found is None:
        raise TypeError("reduce() of empty iterable with no initial value")
    return np.array(sorted(found), dtype=float)


def _roots_in_unit_interval(terms):
    """The real roots between 0 and 1 (a little beyond) of a polynomial, the constant term first: between two places where
    the derivative is zero there is one at most."""
    while len(terms) > 0 and terms[-1] == 0:
        terms = terms[:-1]
    if len(terms) < 2:
        return []

    def f(t):
        r = 0.0
        for c in reversed(terms):
            r = r * t + c
        return r

    scale = max(abs(c) for c in terms)
    places = [-1e-6, *_roots_in_unit_interval([k * terms[k] for k in range(1, len(terms))]), 1 + 1e-6]
    roots = [t for t in places[1:-1] if abs(f(t)) < 1e-14 * scale]
    for a, b in zip(places[:-1], places[1:]):
        fa, fb = f(a), f(b)
        if fa == 0 or fb == 0 or (fa < 0) == (fb < 0):
            roots += [t for t, v in ((a, fa), (b, fb)) if v == 0]
            continue
        for _ in range(100):
            m = (a + b) / 2
            if (f(m) < 0) == (fa < 0):
                a = m
            else:
                b = m
        roots.append((a + b) / 2)
    return sorted(_distinct(roots))


def _distinct(items):
    out = []
    for x in items:
        if all(abs(x - y) > 1e-9 for y in out):
            out.append(x)
    return out


def point_lies_on_bezier(point, control_points, round_to=1e-6):
    return len(proportions_along_bezier_curve_for_point(point, control_points, round_to)) > 0


def is_closed(points):
    start, end = points[0], points[-1]
    return all(abs(e - s) <= 1e-8 + 1e-5 * abs(s) for s, e in zip(start, end))


# ---------------------------------------------------------------- paths
def straight_path():
    return interpolate


def path_along_circles(arc_angle, circles_centers, axis=(0.0, 0.0, 1.0)):
    unit_axis = normalize(axis, fall_back=np.array([0.0, 0.0, 1.0]))

    def path(start_points, end_points, alpha):
        back = circles_centers + np.dot(end_points - circles_centers, rotation_matrix(-arc_angle, unit_axis).T)
        turn = rotation_matrix(alpha * arc_angle, unit_axis)
        return circles_centers + np.dot(interpolate(start_points, back, alpha) - circles_centers, turn.T)
    return path


def path_along_arc(arc_angle, axis=(0.0, 0.0, 1.0)):
    if abs(arc_angle) < 0.01:
        return straight_path()
    unit_axis = normalize(axis, fall_back=np.array([0.0, 0.0, 1.0]))

    def path(start_points, end_points, alpha):
        vects = end_points - start_points
        centers = start_points + 0.5 * vects
        if arc_angle != math.pi:
            centers = centers + np.cross(unit_axis, vects / 2.0) / np.tan(arc_angle / 2)
        return centers + np.dot(start_points - centers, rotation_matrix(alpha * arc_angle, unit_axis).T)
    return path


def clockwise_path():
    return path_along_arc(-math.pi)


def counterclockwise_path():
    return path_along_arc(math.pi)


def spiral_path(angle, axis=(0.0, 0.0, 1.0)):
    if abs(angle) < 0.01:
        return straight_path()
    unit_axis = normalize(axis, fall_back=np.array([0.0, 0.0, 1.0]))

    def path(start_points, end_points, alpha):
        turn = rotation_matrix((alpha - 1) * angle, unit_axis)
        return start_points + alpha * np.dot(end_points - start_points, turn.T)
    return path


# ---------------------------------------------------------------- simple_functions
def binary_search(function, target, lower_bound, upper_bound, tolerance=1e-4):
    lh, rh = lower_bound, upper_bound
    mh = (lh + rh) / 2
    while abs(rh - lh) > tolerance:
        mh = (lh + rh) / 2
        lx, mx, rx = function(lh), function(mh), function(rh)
        if lx == target:
            return lh
        if rx == target:
            return rh
        if lx <= target <= rx:
            if mx > target:
                rh = mh
            else:
                lh = mh
        elif lx > target > rx:
            lh, rh = rh, lh
        else:
            return None
    return mh


def choose(n, k):
    return math.comb(n, k)


def clip(a, min_a, max_a):
    if a < min_a:
        return min_a
    elif a > max_a:
        return max_a
    return a


def sigmoid(x):
    return 1.0 / (1 + np.exp(-x))


# ---------------------------------------------------------------- rate_functions
def not_quite_there(func, proportion=0.7):
    def result(t):
        return proportion * func(t)
    return result


def squish_rate_func(func, a=0.4, b=0.6):
    def result(t):
        if a == b:
            return a
        if t < a:
            return func(0.0)
        if t > b:
            return func(1.0)
        return func((t - a) / (b - a))
    return result


# ---------------------------------------------------------------- iterables
def adjacent_n_tuples(objects, n):
    objects = list(objects)
    return zip(*[[*objects[k:], *objects[:k]] for k in range(n)])


def adjacent_pairs(objects):
    return adjacent_n_tuples(objects, 2)


def all_elements_are_instances(iterable, Class):
    return all(isinstance(e, Class) for e in iterable)


def concatenate_lists(*list_of_lists):
    return [item for lst in list_of_lists for item in lst]


def list_difference_update(l1, l2, *, key=None):
    if key is None:
        l2 = list(l2)
        return [e for e in l1 if e not in l2]
    keys = [key(e) for e in l2]
    return [e for e in l1 if key(e) not in keys]


def list_update(l1, l2, *, key=None):
    l2 = list(l2)
    return list_difference_update(l1, l2, key=key) + l2


def listify(obj):
    if isinstance(obj, str):
        return [obj]
    try:
        return list(obj)
    except TypeError:
        return [obj]


def tuplify(obj):
    return tuple(listify(obj))


def make_even(iterable_1, iterable_2):
    list_1, list_2 = list(iterable_1), list(iterable_2)
    length = max(len(list_1), len(list_2))
    return ([list_1[(n * len(list_1)) // length] for n in range(length)], [list_2[(n * len(list_2)) // length] for n in range(length)])


def make_even_by_cycling(iterable_1, iterable_2):
    list_1, list_2 = list(iterable_1), list(iterable_2)
    length = max(len(list_1), len(list_2))
    return [list_1[n % len(list_1)] for n in range(length)], [list_2[n % len(list_2)] for n in range(length)]


def remove_list_redundancies(lst):
    out = []
    for x in reversed(list(lst)):
        if x not in out:
            out.append(x)
    out.reverse()
    return out


def remove_nones(sequence):
    return [x for x in sequence if x]


def stretch_array_to_length(nparray, length):
    curr_len = len(nparray)
    if curr_len > length:
        raise Warning("Trying to stretch array to a length shorter than its own")
    return nparray[np.array([int(k / float(length) * curr_len) for k in range(length)])]


# ================================================================ not in `from manim import *`
def norm_squared(v):
    return sum(x * x for x in v)


def cross(v1, v2):
    x1, y1, z1 = v1
    x2, y2, z2 = v2
    return np.array([y1 * z2 - z1 * y2, z1 * x2 - x1 * z2, x1 * y2 - y1 * x2])


def rotation_matrix_transpose_from_quaternion(quat):
    quat_inv = quaternion_conjugate(quat)
    return [np.array(quaternion_mult(quat, [0, *basis], quat_inv)[1:]) for basis in [[1, 0, 0], [0, 1, 0], [0, 0, 1]]]


def rotation_matrix_from_quaternion(quat):
    return np.array(rotation_matrix_transpose_from_quaternion(quat)).T


def rotation_matrix_transpose(angle, axis):
    if axis[0] == 0 and axis[1] == 0:
        return rotation_about_z(angle * np.sign(axis[2])).T
    return rotation_matrix(angle, axis).T


def normalize_along_axis(array, axis):
    norms = np.sqrt((array * array).sum(axis))
    norms[norms == 0] = 1
    array /= np.repeat(norms, array.shape[axis]).reshape(array.shape)
    return array


def get_quadratic_approximation_of_cubic(a0, h0, h1, a1):
    a0, h0, h1, a1 = np.array(a0, dtype=float), np.array(h0, dtype=float), np.array(h1, dtype=float), np.array(a1, dtype=float)
    m0, m1 = 0.25 * (3 * h0 + a0), 0.25 * (3 * h1 + a1)
    k = 0.5 * (m0 + m1)
    rows = [a0, m0, k, k, m1, a1]
    if len(a0.shape) == 1:
        return np.array(rows)
    return np.array([r[i] for i in range(len(a0)) for r in rows])


def batch_by_property(items, property_func):
    out, batch, prop = [], [], None
    for item in items:
        p = property_func(item)
        if p != prop:
            if len(batch) > 0:
                out.append((batch, prop))
            prop, batch = p, [item]
        else:
            batch.append(item)
    if len(batch) > 0:
        out.append((batch, prop))
    return out


def resize_array(nparray, length):
    n = len(nparray)
    return nparray if n == length else nparray[np.array([k % n for k in range(length)])]


def resize_preserving_order(nparray, length):
    n = len(nparray)
    if n == length:
        return nparray
    return nparray[np.array([k * n // length for k in range(length)])]


def resize_with_interpolation(nparray, length):
    n = len(nparray)
    if n == length:
        return nparray
    out = []
    for ci in np.linspace(0, n - 1, length):
        lh, rh, a = int(ci), math.ceil(ci), ci % 1
        out.append((1 - a) * nparray[lh] + a * nparray[rh])
    return np.array(out)


def uniq_chain(*args):
    out = []
    for lst in args:
        for x in lst:
            if x not in out:
                out.append(x)
    return iter(out)
