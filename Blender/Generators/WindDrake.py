from pathlib import Path
import bpy, math
from math import pi,sin,cos
from mathutils import Vector as V
d=Path(__file__).resolve().parent
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.unit_settings.scale_length=.01
bpy.context.scene.unit_settings.system='METRIC'
# Windborne drake. Centimetres. X forward, Z up.
verts=[];faces=[];groups=[];mats=[]
def v(p,g):
 verts.append(V(p));groups.append({g:1} if type(g)==str else g);return len(verts)-1
def f(ids,k=0):faces.append(ids);mats.append(k)
def tube(path,r,g='Chest',n=10,s=1):
 pts=[V(q) for q in path]
 for j,p in enumerate(pts):
  t=(pts[min(j+1,len(pts)-1)]-pts[max(0,j-1)]).normalized()
  b=t.cross(V((0,0,1)) if abs(t.z)<.88 else V((0,1,0))).normalized()
  if j and b.dot(prev)<0:b.negate()
  prev=b
  c=t.cross(b)
  o=len(verts)
  for k in range(n):
   a=k*2*pi/n
   v(p+r[j]*(b*cos(a)+s*c*sin(a)),g[j] if type(g)==list else g)
   if j:f((o+k-n,o+(k+1)%n-n,o+(k+1)%n,o+k))
  if not j:f(tuple(reversed(range(o,o+n))))
 f(tuple(range(o,o+n)))
def spike(a,b,r,g):tube([a,b],[r,.38],g,6)
bones=[('Root',(0,0,0),None),('Chest',(0,0,0),'Root'),('Neck',(130,0,35),'Chest'),('Skull',(385,0,92),'Neck')]
tube([(-232,0,-7),(-204,0,2),(-125,0,1),(-35,0,6),(60,0,19),(103,0,27),(153,0,38),(202,0,63),(260,0,92),(317,0,106),(376,0,97),(420,0,88),(441,0,89),(505,0,80),(525,0,82)],[25,51,77,78,95,81,61,48,38,34,30,50,47,29,18],['Chest']*7+['Neck']*4+['Skull']*4,16,1.15)
tube([(408,0,65),(463,0,51),(514,0,54)],[27,22,12],'Skull',8,.6)
tail=[(-175,0,0),(-274,7,-17),(-389,23,-48),(-505,44,-62),(-632,73,-57),(-745,81,-32),(-857,55,2),(-987,10,33),(-1080,-30,39)]
for i,p in enumerate(tail[:-1]):bones.append(('Tail'+str(i),p,'Chest' if not i else 'Tail'+str(i-1)))
tube(tail,[58,45,33,23,17,13,10,7,.5],['Tail'+str(min(i,7)) for i in range(9)],12)
for x,z in [(-180,53),(-135,73),(-85,82),(-30,91),(20,111),(71,117),(120,104),(168,100),(211,108),(253,130),(295,139),(338,140),(381,126)]:
 spike((x,0,z-15),(x-41,0,z+32),17,'Chest' if x<160 else 'Neck')
for s,l in [(1,'Left'),(-1,'Right')]:
 def q(x,y,z):return V((x,y*s,z))
 for j in range(3):
  spike(q(427-j*14,25,118-j*22),q(312-j*11,54+j*8,192-j*35),19,'Skull')
 spike(q(448,26,76),q(395,66,58),13,'Skull')
 for u in [0,1]:
  x=86-230*u
  tube([q(x,50,0),q(x-66,92,-57),q(x-109,116,-84),q(x-50,117,-138),q(x-98,115,-151)],[37,29,20,13,17],'Chest',9)
  for j in [-1,0,1]:
   tube([q(x-94,115,-144),q(x-124,115+j*16,-167),q(x-142,115+j*21,-157)],[10,6,.35],'Chest',6)
 for small in [0,1]:
  a=l+str(small)+'Wing';b=a+'Tip'
  def wing(x,y,z):return q(x,y,z) if not small else q(x*.68-159,y*.64,z*.67-35)
  bones.extend([(a,wing(65,52,40),'Chest'),(b,wing(210,488,80),a)])
  def bind(y):
   t=min(1,max(0,(y-430)/130))
   return {a:1-t,b:t}
  tube([wing(66,50,33),wing(0,188,74),wing(-18,228,62),wing(124,375,88),wing(221,484,93),wing(254,536,97)],[46,35,29,23,24,12] if not small else [29,22,20,16,15,7],a,9)
  spike(wing(220,481,94),wing(310,515,144),15 if not small else 10,a)
  rays=[(76,1115,-1),(-103,949,-36),(-232,813,-66),(-335,636,-88),(-359,434,-103),(-318,256,-68),(-195,78,-22)]
  root=V((212,485,90))
  def ray(j,t):
   end=V(rays[j]);p=root.lerp(end,t)
   return p+V((sin(pi*t)*(72-14*j),0,36*sin(pi*t)))
  for j in range(len(rays)):
   pts=[ray(j,i/10) for i in range(11)]
   tube([wing(*p) for p in pts],[(1-i/10)**.8*(15 if not small else 9)+1 for i in range(11)],[bind(p.y) for p in pts],7)
  for j in range(len(rays)-1):
   off=len(verts)
   for i in range(13):
    t=i/12
    for k in range(13):
     u=k/12
     tt=.014+t*.986-(.11+.015*j)*sin(u*pi)*t**4
     p=ray(j,tt).lerp(ray(j+1,tt),u)
     p.z+=sin(u*pi)*t*(14+8*sin(pi*t))
     v(wing(*p),bind(p.y))
     if i and k:
      z=off+i*13+k;f((z-14,z-13,z,z-1),1)
  # Web at elbow
  for pts in [[(65,53,40),(-18,228,62),(210,488,90),(-195,78,-22)],[(210,488,90),(-18,228,62),(130,375,88)]]:
   f(tuple(v(wing(*p),a) for p in pts),1)
mesh=bpy.data.meshes.new('Stormwing')
mesh.from_pydata(verts,[],faces)
ob=bpy.data.objects.new('Stormwing',mesh)
bpy.context.collection.objects.link(ob)
for key,color in [('Slate',(.11,.08,.055,1)),('Vellum',(.31,.19,.11,1))]:
 m=bpy.data.materials.new(key);m.diffuse_color=color;mesh.materials.append(m)
for p,k in zip(mesh.polygons,mats):p.material_index=k;p.use_smooth=True
rig=bpy.data.objects.new('Armature',bpy.data.armatures.new('FlightRig'))
bpy.context.collection.objects.link(rig)
bpy.context.view_layer.objects.active=rig
rig.select_set(True)
bpy.ops.object.mode_set(mode='EDIT')
for name,p,parent in bones:
 b=rig.data.edit_bones.new(name);b.head=p;b.tail=V(p)+V((0,38,0))
 if parent:b.parent=rig.data.edit_bones[parent]
bpy.ops.object.mode_set(mode='OBJECT')
for name,p,parent in bones:ob.vertex_groups.new(name=name)
for i,g in enumerate(groups):
 for key,w in g.items():
  if w>0:ob.vertex_groups[key].add([i],w,'REPLACE')
ob.parent=rig;ob.modifiers.new('Soar','ARMATURE').object=rig
sc=bpy.context.scene
sc.frame_start=1;sc.frame_end=61;sc.render.fps=24
for i in range(61):
 t=pi*i/30
 for b in rig.pose.bones:
  x=b.name
  if x=='Root':continue
  b.rotation_mode='XYZ'
  if x=='Chest':
   b.location=(0,0,-24*cos(t-.32));b.keyframe_insert('location',frame=1+i)
   b.rotation_euler=(.021*sin(t),.04*sin(t),0)
  if x in ['Neck','Skull']:b.rotation_euler=(0,.085*cos(t-.3),.043*sin(t+.3))
  if x.startswith('Tail'):
   j=int(x[-1]);b.rotation_euler=(0,.059*sin(t-j*.36),.073*sin(t-j*.55))
  if 'Wing' in x:
   s=1 if 'Left' in x else -1
   u=t-(.56 if '1Wing' in x else 0)
   if x.endswith('Tip'):b.rotation_euler=(s*(-.17+.43*sin(u-1.74)),.11*cos(u),s*.11*cos(u))
   else:b.rotation_euler=(s*(.16+.548*sin(u)+.083*sin(2*u)),.045*cos(u),s*.085*cos(u))
  b.keyframe_insert('rotation_euler',frame=i+1)
sc.frame_set(1)
bpy.context.preferences.filepaths.save_version=0
bpy.ops.wm.save_as_mainfile(filepath=str(d/'Stormwing.blend'))
bpy.ops.export_scene.fbx(filepath=str(d/'Stormwing.fbx'),bake_anim=True,bake_anim_simplify_factor=0,bake_anim_use_all_actions=False,bake_anim_use_nla_strips=False,object_types={'ARMATURE','MESH'},add_leaf_bones=False,mesh_smooth_type='FACE')
print(len(bones),len(verts))
