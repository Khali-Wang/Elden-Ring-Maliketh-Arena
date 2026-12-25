from pathlib import Path
import bpy, math
from math import pi,sin,cos
from mathutils import Vector as V
d=Path(__file__).resolve().parent
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.unit_settings.scale_length=.01
bpy.context.scene.unit_settings.system='METRIC'
import random,bmesh
rng=random.Random(812)
U=rng.uniform
def layer(name,centers):
 verts=[];faces=[]
 def shard(theta,elev,dist,radius):
  az=math.radians(theta)
  el=math.radians(elev)
  center=V((cos(az)*cos(el),-sin(az)*cos(el),sin(el)))*dist
  from mathutils import Euler
  m=Euler((U(-2,2),U(-2,2),U(-3,3))).to_matrix()
  count=rng.randint(4,8)
  h=U(.42,1.14)
  rx=U(.7,1.45)
  shape=[(2*pi*(i+U(-.24,.24))/count,U(.69,1.18)) for i in range(count)]
  a=len(verts)
  for z in [-1,1]:
   for i,(t,r) in enumerate(shape):
    f=U(.68,1.08)
    v=V((r*cos(t)*rx*f,r*sin(t)*f,h*(z+U(-.3,.3))))
    verts.append(center+m@v*radius)
  for i in range(count):
   j=(i+1)%count
   faces.append((a+i,a+j,a+j+count,a+i+count))
  faces.extend([tuple(reversed(range(a,a+count))),tuple(range(a+count,a+count*2))])
 number=0
 for az,el,dist,w,ht,n,lo,hi in centers:
  for i in range(n):
   t=U(-1,1)
   e=el+4*sin(t*3+az)+rng.gauss(0,ht)
   th=az+w*t+1.7*sin(i)
   if e<9:continue
   r=lo+(hi-lo)*rng.random()**5
   shard(th,e,dist*U(.76,1.28),r)
   number+=1
 print(name,number)
 mesh=bpy.data.meshes.new(name)
 mesh.from_pydata(verts,[],faces)
 mesh.update()
 ob=bpy.data.objects.new(name,mesh)
 bpy.context.collection.objects.link(ob)
 bpy.ops.object.select_all(action='DESELECT')
 ob.select_set(True)
 bpy.context.view_layer.objects.active=ob
 bpy.ops.export_scene.fbx(filepath=str(d/(name+'.fbx')),use_selection=True,object_types={'MESH'},bake_anim=False,mesh_smooth_type='FACE')
layer('HighShards',[(-36,43,25500,48,6,175,32,435),(-43,39,28900,19,7,22,159,723),(-59,23,22700,6,7,24,29,297),(-4,48,26500,31,6,110,43,350),(26,36,22500,14,5,35,30,302)])
layer('CinderBelt',[(-39,42,16700,26,3,385,5,61),(-58,31,14600,5,6,116,9,91),(-23,34,13200,13,4,203,9,80),(-10,19,10800,7,3,123,5,49),(28,29,14700,19,4,247,8,60)])
layer('BrokenCrest',[(-12,31,14500,6,2,44,30,190),(-5,27,14200,6,2,39,37,173),(-29,25,13900,4,4,49,24,133),(-50,25,13900,4,3,48,13,108)])
bpy.context.preferences.filepaths.save_version=0
bpy.ops.wm.save_as_mainfile(filepath=str(d/'Splinters.blend'))
