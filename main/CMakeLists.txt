idf_component_register(
    SRCS "main.c"
    PRIV_REQUIRES ring0_kernel ring1_builtins ring2_medo ring2_medomax web_ide app_update
)