# Default to this environment's driver without overriding an explicit user choice.
_dvz_conda_level=${CONDA_SHLVL:-0}
_dvz_conda_icd="$CONDA_PREFIX/share/vulkan/icd.d/MoltenVK_icd.json"
case "$_dvz_conda_level" in *[!0-9]*) return 0 ;; esac
if [ -f "$_dvz_conda_icd" ] && [ -z "${VK_ICD_FILENAMES+x}" ] && [ -z "${VK_ADD_DRIVER_FILES+x}" ]; then
    if [ -z "${VK_DRIVER_FILES+x}" ] || { [ -n "${_DVZ_CONDA_DRIVER_OWNED:-}" ] && [ "$VK_DRIVER_FILES" = "$_DVZ_CONDA_DRIVER_OWNED" ]; }; then
        _dvz_conda_backup="_DVZ_CONDA_DRIVER_VALUE_$_dvz_conda_level"
        _dvz_conda_present="_DVZ_CONDA_DRIVER_SET_$_dvz_conda_level"
        _dvz_conda_owner="_DVZ_CONDA_DRIVER_OWNER_$_dvz_conda_level"
        _dvz_conda_active="_DVZ_CONDA_DRIVER_ACTIVE_$_dvz_conda_level"
        if [ "$(printenv "$_dvz_conda_active" || true)" = 1 ] && [ "${VK_DRIVER_FILES-}" = "$_dvz_conda_icd" ]; then
            unset _dvz_conda_level _dvz_conda_icd _dvz_conda_backup _dvz_conda_present _dvz_conda_owner _dvz_conda_active
            return 0
        fi
        export "$_dvz_conda_backup=${VK_DRIVER_FILES-}"
        export "$_dvz_conda_present=${VK_DRIVER_FILES+x}"
        export "$_dvz_conda_owner=${_DVZ_CONDA_DRIVER_OWNED-}"
        export "$_dvz_conda_active=1"
        export VK_DRIVER_FILES="$_dvz_conda_icd"
        export _DVZ_CONDA_DRIVER_OWNED="$_dvz_conda_icd"
    fi
fi
unset _dvz_conda_level _dvz_conda_icd _dvz_conda_backup _dvz_conda_present _dvz_conda_owner _dvz_conda_active
