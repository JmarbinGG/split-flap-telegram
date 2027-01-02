# Endplate L clean-up: removes the strain-relief ring left behind when the plate was deepened 14 mm
# (one piece of it floated), flares and fuses the two screw pegs, and clears the rod nut in one corner.
# usage: fix_endplate_l.py <old Endplate L - ESP32 box.stl> <output folder>
import sys,numpy as np,trimesh,manifold3d as mf
M=mf.Manifold
def load(p):
    m=trimesh.load(p);return M(mf.Mesh(np.array(m.vertices,np.float32),np.array(m.faces,np.uint32)))
def cyl(x,y,r,z0,z1,r2=None): return M.cylinder(z1-z0,r,r if r2 is None else r2,96).translate([x,y,z0])
SRC,O=sys.argv[1:3]
e=load(SRC);b=e.bounding_box();shift=np.array([-(b[0]+39),-(b[1]+40),-b[2]]);e=e.translate(shift.tolist())  # outside face on z 0
old=e
# leftover ring, z 16.5 to 18.5, cut back to the side wall
e-=M.cube([16.9,17,2.3]).translate([20,-26,16.4])
# pegs: 45 degree flare into the floor, then reopen bore and countersink
for x,y in ((-26.38,27.38),(24.27,-28.93)):
    e+=cyl(x,y,6,1.3,1.5)+cyl(x,y,6,1.5,4,3.5)
    e-=cyl(x,y,1.7,-1,20)+cyl(x,y,3.36,0,1.5,1.86)
# rod nut corner (rod at -19.3, 31.7 in the module frame)
e-=cyl(-33.03,33.11,3.3,9,15.8)
parts=[p for p in e.decompose() if p.volume()>.01];assert len(parts)==1,len(parts)
e=parts[0];peg=cyl(0,0,3.5,0,14.1)-cyl(0,0,1.7,-1,15)
for m,n in ((e.translate((-shift).tolist()),'Endplate L - ESP32 box.stl'),(peg,'Endplate L spare peg.stl')):
    q=m.simplify(.002).to_mesh();t=trimesh.Trimesh(q.vert_properties[:,:3],q.tri_verts);assert t.is_watertight
    t.export(O+'/'+n);print(n,len(t.faces),t.bounds.round(2).tolist(),round(t.volume),'mm3')
print('removed',round((old-e).volume(),1),'added',round((e-old).volume(),1))
