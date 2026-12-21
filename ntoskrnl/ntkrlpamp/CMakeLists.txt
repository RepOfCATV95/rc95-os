# IA-32 multiprocessor PAE image. ntkrnlmp includes CONFIG_SMP and mproc.c.
# Use the conventional NT filename, retaining this existing directory name.
rc95_add_pae_kernel_image(ntkrpamp ntkrnlmp)

# Also accept the directory spelling as a build target.
add_custom_target(ntkrlpamp)
add_dependencies(ntkrlpamp ntkrpamp)
