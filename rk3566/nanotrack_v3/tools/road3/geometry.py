"""VisDrone source labels -> high confidence triples and explicit unknown areas.

All boxes here use half-open XYXY coordinates in *source* pixels.
"""
from collections import defaultdict
from dataclasses import dataclass
from math import hypot


@dataclass(frozen=True)
class Object:
    cat: int
    box: tuple
    track: int
    occlusion: int = 0


def area(b):
    return max(0, b[2] - b[0]) * max(0, b[3] - b[1])


def center(b):
    return (b[0] + b[2]) * .5, (b[1] + b[3]) * .5


def short(b):
    return min(b[2] - b[0], b[3] - b[1])


def intersect(a, b):
    return max(a[0], b[0]), max(a[1], b[1]), min(a[2], b[2]), min(a[3], b[3])


def union(a, b):
    return min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3])


def iou(a, b):
    both = area(intersect(a, b))
    return both / max(1, area(a) + area(b) - both)


def fraction(a, b):
    return area(intersect(a, b)) / max(1, area(a))


def associate(human, bike):
    """Person must straddle the top of the cycle, not merely touch a wheel."""
    x, y = center(human)
    bx, by = center(bike)
    w, h = bike[2] - bike[0], bike[3] - bike[1]
    ph = human[3] - human[1]
    if y > by + .13*h or abs(x - bx) > .58*w or human[3] < bike[1] + .08*h:
        return 0.
    if ph < .32*h or ph > 3.5*h:
        return 0.
    overlap = area(intersect(human, bike)) / max(1, min(area(human), area(bike)))
    if overlap < .18:
        return 0.
    return overlap * .65 + .35 * (1 - abs(x-bx)/max(w, 1))


def temporal(person, bike, neighbors):
    """Require the *same* two track IDs, appropriate geometry and shared motion."""
    if not neighbors or person.track <= 0 or bike.track <= 0:
        return False
    dx, dy = center(person.box)
    x, y = center(bike.box)
    votes = 0
    for frame in neighbors:
        p, b = frame.get(person.track), frame.get(bike.track)
        if not p or not b or p.cat != person.cat or b.cat != bike.cat:
            continue
        px, py = center(p.box)
        bx, by = center(b.box)
        if (associate(p.box, b.box) >= .40 and
                hypot(px-bx-(dx-x), py-by-(dy-y)) <= max(4, .28*short(bike.box))):
            votes += 1
    return votes >= 2


def road_labels(objects, neighbors=(), *, rider_groups=None):
    """Return (class, box, source_id), masked regions and empty-cycle proposals.

    A non-standing person is not automatically a rider. Multiple plausible bikes
    for one person invalidate the pairing. Multiple unambiguous passengers on a
    single cycle contribute to just one envelope. A category-1 pusher stays a
    pedestrian. A lone cycle is *unknown* until confirmed by offline teachers.
    """
    # Optional trace of the source occupants, without changing label generation.
    people = [o for o in objects if o.cat in (1, 2)]
    cycles = [o for o in objects if o.cat in (3, 7, 10)]
    cars = [o for o in objects if o.cat in (4, 5, 6, 8, 9)]
    ignored = [o.box for o in objects if o.cat not in range(1, 11)]
    labels = [(2, o.box, o.track) for o in cars]
    members = defaultdict(list)
    rejected = set()
    near = set()
    for person in people:
        touching = [b for b in cycles if area(intersect(person.box, b.box))]
        near.update(touching)
        # A standing pedestrian beside a parked car can overlap it in projection.
        if person.cat == 2 and any(fraction(person.box, c.box) >= .9 for c in cars):
            ignored.append(person.box)
            continue
        if person.cat == 1 or not touching:
            labels.append((0, person.box, person.track))
            continue
        scores = sorted(((associate(person.box, b.box), b) for b in touching),
                        key=lambda pair: -pair[0])
        score, bike = scores[0]
        ambiguous = len(scores) > 1 and score - scores[1][0] < .13
        stable = temporal(person, bike, neighbors)
        if (ambiguous or score < (.40 if stable else .51)
                or (neighbors and not stable) or person.occlusion > 1 and not stable):
            ignored.append(person.box)
            rejected.update(b for s, b in scores if s >= .35)
        else:
            members[bike].append(person)
    uncertain = []
    for bike in cycles:
        riders = members[bike]
        if not riders or bike in rejected or len(riders) > 3:
            ignored.append(bike.box)
            ignored.extend(p.box for p in riders)
            if bike not in near and bike.cat in (3, 10):
                uncertain.append(bike.box)
            continue
        box = bike.box
        for person in riders:
            box = union(box, person.box)
        labels.append((1, box, bike.track))
        if rider_groups is not None:
            rider_groups[bike.track] = [person.track for person in riders]
    return labels, ignored, uncertain


def local_box(box, roi):
    b = intersect(box, roi)
    return [b[0] - roi[0], b[1] - roi[1], b[2] - roi[0], b[3] - roi[1]]


def crop_labels(labels, ignored, roi):
    """Keep useful partially visible objects. Do not silently train on fragments."""
    result, masks = [], []
    for cls, box, _ in labels:
        visible = fraction(box, roi)
        if not visible:
            continue
        clipped = local_box(box, roi)
        if visible >= .42 and short(clipped) >= 4:
            result.append([cls, *clipped])
        else:
            masks.append(clipped)
    masks.extend(local_box(b, roi) for b in ignored if area(intersect(b, roi)))
    return result, masks
