import sys
p='/home/claude/kernengine.de/kern/tools/kern_lehrer.cpp'; s=open(p).read()
old='''    duck = game::add_micro_duck(level, {0, 0, 0});
    level.find(duck)->controller->autonomous = false;'''
new='''    duck = game::add_micro_duck(level, {0, 0, 0});
    if (const char* e = std::getenv("KERN_HZ")) level.world.step_hz = static_cast<f32>(std::atof(e));
    if (const char* e = std::getenv("KERN_SUB")) level.world.substeps = std::atoi(e);
    if (const char* e = std::getenv("KERN_CH")) level.world.contact_hertz = static_cast<f32>(std::atof(e));
    if (const char* e = std::getenv("KERN_CD")) level.world.contact_damping = static_cast<f32>(std::atof(e));
    if (const char* e = std::getenv("KERN_CS")) level.world.contact_speed = static_cast<f32>(std::atof(e));
    level.find(duck)->controller->autonomous = false;'''
if sys.argv[1]=='on':
    assert old in s; s=s.replace(old,new,1)
else:
    assert new in s; s=s.replace(new,old,1)
open(p,'w').write(s)
