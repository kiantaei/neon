//! Any-hit ray queries for shadows and ambient occlusion.
//!
//! Two levels of bounding volume hierarchy: one per mesh over its triangles
//! (object space, shared by all its instances) and one over the instances'
//! world-space boxes. A ray therefore tests a handful of boxes and triangles
//! instead of every object in the scene, and shadows follow real silhouettes
//! instead of falling back to a bounding box or a hard screen-space guess.
//!
//! Everything here is deterministic: the trees are built by median split with a
//! total ordering on centres, and triangle hits use Möller-Trumbore, so the same
//! scene and camera always produce the same image on every worker count.

use std::sync::Arc;

use crate::mesh::Mesh;
use crate::render::{Instance, Material};
use crate::viewport::Vec3;

/// Triangles per leaf before the hierarchy splits.
const LEAF_SIZE: usize = 4;

#[derive(Clone, Copy)]
struct Aabb {
    min: Vec3,
    max: Vec3,
}

impl Aabb {
    const EMPTY: Self = Self {
        min: Vec3 {
            x: f32::INFINITY,
            y: f32::INFINITY,
            z: f32::INFINITY,
        },
        max: Vec3 {
            x: f32::NEG_INFINITY,
            y: f32::NEG_INFINITY,
            z: f32::NEG_INFINITY,
        },
    };

    fn include(&mut self, p: Vec3) {
        self.min = Vec3::new(self.min.x.min(p.x), self.min.y.min(p.y), self.min.z.min(p.z));
        self.max = Vec3::new(self.max.x.max(p.x), self.max.y.max(p.y), self.max.z.max(p.z));
    }

    /// Slab test. `t_max` bounds the search so short rays stay cheap.
    #[inline]
    fn hit(&self, ray: &Ray, t_max: f32) -> bool {
        let x0 = (self.min.x - ray.origin.x) * ray.inverse.x;
        let x1 = (self.max.x - ray.origin.x) * ray.inverse.x;
        let y0 = (self.min.y - ray.origin.y) * ray.inverse.y;
        let y1 = (self.max.y - ray.origin.y) * ray.inverse.y;
        let z0 = (self.min.z - ray.origin.z) * ray.inverse.z;
        let z1 = (self.max.z - ray.origin.z) * ray.inverse.z;
        let near = x0.min(x1).max(y0.min(y1)).max(z0.min(z1)).max(0.0);
        let far = x0.max(x1).min(y0.max(y1)).min(z0.max(z1)).min(t_max);
        near <= far
    }

    /// Slab test returning the entry distance, or `f32::INFINITY` on miss.
    #[inline]
    fn hit_t(&self, ray: &Ray, t_max: f32) -> f32 {
        let x0 = (self.min.x - ray.origin.x) * ray.inverse.x;
        let x1 = (self.max.x - ray.origin.x) * ray.inverse.x;
        let y0 = (self.min.y - ray.origin.y) * ray.inverse.y;
        let y1 = (self.max.y - ray.origin.y) * ray.inverse.y;
        let z0 = (self.min.z - ray.origin.z) * ray.inverse.z;
        let z1 = (self.max.z - ray.origin.z) * ray.inverse.z;
        let near = x0.min(x1).max(y0.min(y1)).max(z0.min(z1)).max(0.0);
        let far = x0.max(x1).min(y0.max(y1)).min(z0.max(z1)).min(t_max);
        if near <= far { near } else { f32::INFINITY }
    }
}

struct Ray {
    origin: Vec3,
    direction: Vec3,
    inverse: Vec3,
}

impl Ray {
    fn new(origin: Vec3, direction: Vec3) -> Self {
        // A zero component would give `0 * infinity` in the box test.
        let inv = |d: f32| 1.0 / if d.abs() < 1e-12 { 1e-12 } else { d };
        Self {
            origin,
            direction,
            inverse: Vec3::new(inv(direction.x), inv(direction.y), inv(direction.z)),
        }
    }
}

struct Node {
    bounds: Aabb,
    /// Leaf: first entry in the item order. Interior: index of the right child
    /// (the left child is always the next node).
    offset: u32,
    /// Zero for interior nodes.
    count: u32,
}

/// A median-split hierarchy over any set of boxes.
struct Tree {
    nodes: Vec<Node>,
    order: Vec<u32>,
}

impl Tree {
    fn build(boxes: &[Aabb]) -> Self {
        let mut order: Vec<u32> = (0..boxes.len() as u32).collect();
        let mut nodes = Vec::new();
        if !boxes.is_empty() {
            split(boxes, &mut order, 0, &mut nodes);
        }
        Self { nodes, order }
    }

    /// `true` as soon as `test` accepts any item whose box the ray enters.
    fn any(&self, ray: &Ray, t_max: f32, mut test: impl FnMut(usize) -> bool) -> bool {
        if self.nodes.is_empty() {
            return false;
        }
        // Median splits keep the depth near log2(n), far below this.
        let mut stack = [0u32; 64];
        let mut top = 1;
        while top > 0 {
            top -= 1;
            let index = stack[top] as usize;
            let node = &self.nodes[index];
            if !node.bounds.hit(ray, t_max) {
                continue;
            }
            if node.count > 0 {
                let first = node.offset as usize;
                if self.order[first..first + node.count as usize]
                    .iter()
                    .any(|&item| test(item as usize))
                {
                    return true;
                }
            } else {
                stack[top] = node.offset;
                stack[top + 1] = index as u32 + 1;
                top += 2;
            }
        }
        false
    }

    /// Visits every item whose box the ray enters closer than `*t_max`, letting
    /// `test` shrink `*t_max` as nearer hits are found (front-to-back order).
    fn visit(&self, ray: &Ray, t_max: &mut f32, mut test: impl FnMut(usize, &mut f32)) {
        if self.nodes.is_empty() {
            return;
        }
        let mut stack = [(0u32, 0.0f32); 64];
        let mut top = 1usize;
        stack[0] = (0, self.nodes[0].bounds.hit_t(ray, *t_max));
        if !stack[0].1.is_finite() {
            return;
        }
        while top > 0 {
            top -= 1;
            let (idx_u32, entry_t) = stack[top];
            if entry_t > *t_max {
                continue;
            }
            let index = idx_u32 as usize;
            let node = &self.nodes[index];
            if node.count > 0 {
                let first = node.offset as usize;
                for &item in &self.order[first..first + node.count as usize] {
                    test(item as usize, t_max);
                }
            } else {
                let left = index + 1;
                let right = node.offset as usize;
                let lt = self.nodes[left].bounds.hit_t(ray, *t_max);
                let rt = self.nodes[right].bounds.hit_t(ray, *t_max);
                let l_hit = lt.is_finite();
                let r_hit = rt.is_finite();
                if l_hit && r_hit {
                    // Push farther child first so closer child is popped first and prunes it.
                    if lt < rt {
                        stack[top] = (right as u32, rt);
                        stack[top + 1] = (left as u32, lt);
                    } else {
                        stack[top] = (left as u32, lt);
                        stack[top + 1] = (right as u32, rt);
                    }
                    top += 2;
                } else if l_hit {
                    stack[top] = (left as u32, lt);
                    top += 1;
                } else if r_hit {
                    stack[top] = (right as u32, rt);
                    top += 1;
                }
            }
        }
    }
}

/// Closest intersection returned by [`Occluders::closest_hit`].
pub(crate) struct Hit {
    pub(crate) point: Vec3,
    pub(crate) normal: Vec3,
    pub(crate) material: Material,
}

fn split(boxes: &[Aabb], order: &mut [u32], first: usize, nodes: &mut Vec<Node>) {
    let mut bounds = Aabb::EMPTY;
    let mut centres = Aabb::EMPTY;
    for &item in order.iter() {
        let b = boxes[item as usize];
        bounds.include(b.min);
        bounds.include(b.max);
        centres.include(b.min.add(b.max).scale(0.5));
    }
    let index = nodes.len();
    nodes.push(Node {
        bounds,
        offset: first as u32,
        count: order.len() as u32,
    });
    if order.len() <= LEAF_SIZE {
        return;
    }
    let size = centres.max.sub(centres.min);
    let axis = |v: Vec3| {
        if size.x >= size.y && size.x >= size.z {
            v.x
        } else if size.y >= size.z {
            v.y
        } else {
            v.z
        }
    };
    let middle = order.len() / 2;
    order.select_nth_unstable_by(middle, |&a, &b| {
        let key = |i: u32| axis(boxes[i as usize].min.add(boxes[i as usize].max));
        key(a).total_cmp(&key(b))
    });
    let (left, right) = order.split_at_mut(middle);
    split(boxes, left, first, nodes);
    let right_index = nodes.len() as u32;
    split(boxes, right, first + middle, nodes);
    nodes[index].offset = right_index;
    nodes[index].count = 0;
}

struct MeshTree {
    /// Each triangle as a corner and two edges, in object space.
    triangles: Vec<(Vec3, Vec3, Vec3)>,
    /// Corresponding vertex normals for smooth interpolated reflection normals.
    normals: Vec<(Vec3, Vec3, Vec3)>,
    tree: Tree,
    bounds: Aabb,
}

impl MeshTree {
    fn build(mesh: &Mesh) -> Self {
        let mut triangles = Vec::new();
        let mut normals = Vec::new();
        let mut boxes = Vec::new();
        let mut bounds = Aabb::EMPTY;
        for face in mesh.indices.chunks_exact(3) {
            let corner = |i: usize| mesh.vertices.get(face[i] as usize);
            let (Some(va), Some(vb), Some(vc)) = (corner(0), corner(1), corner(2)) else {
                continue;
            };
            let (a, b, c) = (va.position, vb.position, vc.position);
            let mut one = Aabb::EMPTY;
            for p in [a, b, c] {
                one.include(p);
                bounds.include(p);
            }
            triangles.push((a, b.sub(a), c.sub(a)));
            normals.push((va.normal, vb.normal, vc.normal));
            boxes.push(one);
        }
        Self {
            tree: Tree::build(&boxes),
            triangles,
            normals,
            bounds,
        }
    }

    fn occluded(&self, ray: &Ray, t_max: f32) -> bool {
        self.tree.any(ray, t_max, |i| {
            let (a, e1, e2) = self.triangles[i];
            // Möller-Trumbore, both sides: a thin or flipped mesh still occludes.
            let p = ray.direction.cross(e2);
            let det = e1.dot(p);
            if det.abs() < 1e-12 {
                return false;
            }
            let inv = 1.0 / det;
            let s = ray.origin.sub(a);
            let u = s.dot(p) * inv;
            if !(0.0..=1.0).contains(&u) {
                return false;
            }
            let q = s.cross(e1);
            let v = ray.direction.dot(q) * inv;
            if v < 0.0 || u + v > 1.0 {
                return false;
            }
            let t = e2.dot(q) * inv;
            t > 1e-4 && t < t_max
        })
    }

    fn closest_hit(&self, ray: &Ray, t_max: &mut f32) -> Option<(f32, Vec3)> {
        let mut best: Option<(f32, Vec3)> = None;
        self.tree.visit(ray, t_max, |i, limit| {
            let (a, e1, e2) = self.triangles[i];
            let p = ray.direction.cross(e2);
            let det = e1.dot(p);
            if det.abs() < 1e-12 {
                return;
            }
            let inv = 1.0 / det;
            let s = ray.origin.sub(a);
            let u = s.dot(p) * inv;
            if !(0.0..=1.0).contains(&u) {
                return;
            }
            let q = s.cross(e1);
            let v = ray.direction.dot(q) * inv;
            if v < 0.0 || u + v > 1.0 {
                return;
            }
            let t = e2.dot(q) * inv;
            if t > 1e-4 && t < *limit {
                *limit = t;
                let w = 1.0 - u - v;
                let (na, nb, nc) = self.normals[i];
                let n = na.scale(w).add(nb.scale(u)).add(nc.scale(v)).normalized();
                best = Some((t, n));
            }
        });
        best
    }
}

struct Placed {
    mesh: usize,
    position: Vec3,
    rotation: [f32; 4],
    inverse_rotation: [f32; 4],
    inverse_scale: Vec3,
    material: Material,
}

/// Reusable object-space triangle BVH cache for scenes whose mesh pool is
/// unchanged across frames (e.g. live playback in Studio or standalone games).
#[derive(Default)]
pub struct MeshCache {
    trees: Vec<Arc<MeshTree>>,
    sigs: Vec<(usize, usize)>,
}

impl MeshCache {
    /// Creates an empty cache.
    #[cfg(test)]
    pub fn new() -> Self {
        Self { trees: Vec::new(), sigs: Vec::new() }
    }

    /// Clears cached trees (call if meshes are replaced in place).
    pub fn clear(&mut self) {
        self.trees = Vec::new();
        self.sigs = Vec::new();
    }

    fn sync(&mut self, meshes: &[Mesh]) {
        let same = self.trees.len() == meshes.len()
            && self.sigs.iter().zip(meshes).all(|(&(v, i), m)| v == m.vertices.len() && i == m.indices.len());
        if !same {
            self.trees.clear();
            self.sigs.clear();
            self.trees.reserve(meshes.len());
            self.sigs.reserve(meshes.len());
            for mesh in meshes {
                self.trees.push(Arc::new(MeshTree::build(mesh)));
                self.sigs.push((mesh.vertices.len(), mesh.indices.len()));
            }
        }
    }
}

/// Everything in a scene that can block light, built once per frame (with
/// object-space mesh hierarchies reused when a [`MeshCache`] is supplied).
pub(crate) struct Occluders {
    meshes: Vec<Arc<MeshTree>>,
    placed: Vec<Placed>,
    tree: Tree,
}

impl Occluders {
    #[cfg(test)]
    pub(crate) fn new(instances: &[Instance], meshes: &[Mesh]) -> Self {
        let mut cache = MeshCache::new();
        Self::new_cached(instances, meshes, &mut cache)
    }

    pub(crate) fn new_cached(instances: &[Instance], meshes: &[Mesh], cache: &mut MeshCache) -> Self {
        cache.sync(meshes);
        let trees = cache.trees.clone();
        let mut placed = Vec::with_capacity(instances.len());
        let mut boxes = Vec::with_capacity(instances.len());
        let safe = |v: f32| if v.abs() < 1e-5 { 1e-5 } else { v };
        for instance in instances {
            let Some(mesh) = trees.get(instance.mesh) else {
                continue;
            };
            if mesh.triangles.is_empty() {
                continue;
            }
            let (lo, hi, s) = (mesh.bounds.min, mesh.bounds.max, instance.scale);
            let mut world = Aabb::EMPTY;
            for corner in 0..8 {
                let p = Vec3::new(
                    if corner & 1 == 0 { lo.x } else { hi.x } * s.x,
                    if corner & 2 == 0 { lo.y } else { hi.y } * s.y,
                    if corner & 4 == 0 { lo.z } else { hi.z } * s.z,
                );
                world.include(p.rotate(instance.rotation).add(instance.position));
            }
            let q = instance.rotation;
            placed.push(Placed {
                mesh: instance.mesh,
                position: instance.position,
                rotation: q,
                inverse_rotation: [-q[0], -q[1], -q[2], q[3]],
                inverse_scale: Vec3::new(1.0 / safe(s.x), 1.0 / safe(s.y), 1.0 / safe(s.z)),
                material: instance.material,
            });
            boxes.push(world);
        }
        Self {
            tree: Tree::build(&boxes),
            meshes: trees,
            placed,
        }
    }

    /// `true` if anything lies along the ray closer than `t_max`. `direction`
    /// must be a unit vector so that `t_max` is a world distance.
    pub(crate) fn occluded(&self, origin: Vec3, direction: Vec3, t_max: f32) -> bool {
        let ray = Ray::new(origin, direction);
        self.tree.any(&ray, t_max, |i| {
            let p = &self.placed[i];
            let local = |v: Vec3| {
                let r = v.rotate(p.inverse_rotation);
                Vec3::new(
                    r.x * p.inverse_scale.x,
                    r.y * p.inverse_scale.y,
                    r.z * p.inverse_scale.z,
                )
            };
            // The direction is not renormalised, so distances stay in world units.
            let ray = Ray::new(local(origin.sub(p.position)), local(direction));
            self.meshes[p.mesh].occluded(&ray, t_max)
        })
    }

    /// Finds the nearest surface hit along a unit ray, used for glossy
    /// ray-traced reflections and secondary bounces.
    pub(crate) fn closest_hit(&self, origin: Vec3, direction: Vec3, mut t_max: f32) -> Option<Hit> {
        let ray = Ray::new(origin, direction);
        let mut best: Option<Hit> = None;
        self.tree.visit(&ray, &mut t_max, |i, limit| {
            let p = &self.placed[i];
            let local = |v: Vec3| {
                let r = v.rotate(p.inverse_rotation);
                Vec3::new(
                    r.x * p.inverse_scale.x,
                    r.y * p.inverse_scale.y,
                    r.z * p.inverse_scale.z,
                )
            };
            let local_ray = Ray::new(local(origin.sub(p.position)), local(direction));
            if let Some((t, local_n)) = self.meshes[p.mesh].closest_hit(&local_ray, limit) {
                let scaled_n = Vec3::new(
                    local_n.x * p.inverse_scale.x,
                    local_n.y * p.inverse_scale.y,
                    local_n.z * p.inverse_scale.z,
                );
                let mut normal = scaled_n.rotate(p.rotation).normalized();
                if normal.dot(direction) > 0.0 {
                    normal = normal.scale(-1.0);
                }
                best = Some(Hit {
                    point: origin.add(direction.scale(t)),
                    normal,
                    material: p.material,
                });
            }
        });
        best
    }
}
