# End enclosure (module 8, right-hand end) that lets 300 mm M3 rods clamp an 8-module board.
# usage: build_end_enclosure.py <split-flap-telegram/stl folder> <output folder>
import sys,numpy as np,trimesh,manifold3d as mf
S,O=sys.argv[1:3]
M,C=mf.Manifold,mf.CrossSection
def load(p):
    m=trimesh.load(p);return M(mf.Mesh(np.array(m.vertices,np.float32),np.array(m.faces,np.uint32)))
def ext(cs,z0,z1): return M.extrude(cs,z1-z0).translate([0,0,z0])
def circ(c,r,z0,z1,r2=None): return M.cylinder(z1-z0,r,r if r2 is None else r2,72).translate([c[0],c[1],z0])
def poly(p): return C([np.array(p,float)])
def hexa(af): return C.circle(af/3**.5,6)          # corners on +-x, same as Morgan's Plate L pockets
A2=-52; AF=5.75; HOLE=1.7; TOP=1.1; LAY=0.28
R1,R2,R3,R4=(-19.28,31.71),(25.52,31.45),(-10.56,-33.2),(46.58,-28.6)
e=load(S+'/modified/Enclosure - outer sensor.stl'); e0=e
# --- front rods 1 and 3: hex pocket in the 2.8 mm wall, open to the inside, 0.8 mm floor
e+=circ(R3,3.9,-36.8,-35.7)                                       # close the sensor-wire groove next to rod 3
e-=ext(poly([(-7.4,-22.5),(-7.4,-28.5),(-1.4,-28.5)]),-37,-35.8)  # and give the wires a wider corner instead
for c in (R1,R3):
    e-=ext(hexa(AF).translate(c),-36.0,-33.0); e-=circ(c,HOLE,-38,-33)
KEEP=circ((0,1),35.5,-34,3)                                        # never cut the curved wall the flaps run against
# --- back rods 2 and 4: thicker column with two side slots
for c,d in ((R2,(np.cos(np.radians(A2)),np.sin(np.radians(A2)))),(R4,(-1.,0.))):
    r=4.9
    boss=circ(c,2.2,-23.7,-21,r)+circ(c,r,-21,TOP)
    e+=boss
    a=np.degrees(np.arctan2(d[1],d[0]))
    def slot(z0,z1):                                               # hex seat, flats along the slot, open along d
        cs=hexa(AF)+C.square([7.0,AF]).translate([0,-AF/2])
        return ext(cs.rotate(a).translate(c),z0,z1)
    def ceiling(z):                                                # lets the round hole bridge cleanly
        s=C.square([AF,2*HOLE],True).rotate(a).translate(c); q=C.square([2*HOLE,2*HOLE],True).rotate(a).translate(c)
        return ext(s,z-.01,z+LAY)+ext(q,z-.01,z+2*LAY)
    for z0,z1 in ((-16.4,-13.2),(-3.6,-0.4)): e=e-(slot(z0,z1)+ceiling(z1)-KEEP)
    e-=circ(c,HOLE,-38,3)
parts=[p for p in e.decompose() if p.volume()>1]; assert len(parts)==1,len(parts); e=parts[0]
# --- spacer that fills Plate L's hex pocket so the nut outside it can be turned
plug=ext(hexa(5.45),0,2.5)-circ((0,0),1.75,-1,4)
for m,n in ((e,'Enclosure - RIGHT END for 300 mm rods.stl'),(plug,'Plate L nut spacer.stl')):
    q=m.simplify(.002).to_mesh();t=trimesh.Trimesh(q.vert_properties[:,:3],q.tri_verts);assert t.is_watertight
    t.export(O+'/'+n);print(n,t.bounds.round(2).tolist(),round(t.volume),'mm3')
print('added',round((e-e0).volume()),'removed',round((e0-e).volume()))
