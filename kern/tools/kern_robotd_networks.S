// The three networks kern_robotd carries itself (tools/kern_robotd.cpp, load_policies): the files of the
// repository, byte for byte, read by the assembler when the daemon is built (build_robotd.sh; the paths
// are under kern/). Nothing else carries them: Kern Studio and the web build load networks as files.
//
//   kern_robotd_walking  kern/policies/velocity_hd1910.onnx: the walking network Kern's Lehrer trained
//                        for the duck with HD-1910 servos - the alpha gait's alpha_walking.onnx
//   kern_robotd_stand    kern/policies/standup_hd1910_heavy.onnx: the stand-up network Kern's Lehrer trained
//                        for the same duck with its heavy head (kern/servos/hd1910-chris.json) - the alpha gait's
//                        alpha_stand.onnx: it stands and gets the duck up after a fall
//   kern_robotd_velstand kern/policies/velstand_hd1910.onnx: the one network Kern's Lehrer trained for
//                        the same duck (it walks, stands, falls and gets up) - the velstand gait's
//                        velstand.onnx
//
// tools/microduck_netze.py --check holds this list against the files and the build script.
    .section .rodata
    .balign 16
    .globl kern_robotd_walking
kern_robotd_walking:
    .incbin "policies/velocity_hd1910.onnx"
kern_robotd_walking_end:
    .balign 16
    .globl kern_robotd_stand
kern_robotd_stand:
    .incbin "policies/standup_hd1910_heavy.onnx"
kern_robotd_stand_end:
    .balign 16
    .globl kern_robotd_velstand
kern_robotd_velstand:
    .incbin "policies/velstand_hd1910.onnx"
kern_robotd_velstand_end:
    .balign 4
    .globl kern_robotd_walking_size
kern_robotd_walking_size:
    .int kern_robotd_walking_end - kern_robotd_walking
    .globl kern_robotd_stand_size
kern_robotd_stand_size:
    .int kern_robotd_stand_end - kern_robotd_stand
    .globl kern_robotd_velstand_size
kern_robotd_velstand_size:
    .int kern_robotd_velstand_end - kern_robotd_velstand
    .section .note.GNU-stack,"",%progbits
