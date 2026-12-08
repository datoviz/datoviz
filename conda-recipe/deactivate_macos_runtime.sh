# Restore a parent environment's selection; retain changes made by the user while active.
_dvz_conda_level=${CONDA_SHLVL:-0}
case "$_dvz_conda_level" in *[!0-9]*) return 0 ;; esac
_dvz_conda_backup="_DVZ_CONDA_DRIVER_VALUE_$_dvz_conda_level"
_dvz_conda_present="_DVZ_CONDA_DRIVER_SET_$_dvz_conda_level"
_dvz_conda_owner="_DVZ_CONDA_DRIVER_OWNER_$_dvz_conda_level"
_dvz_conda_active="_DVZ_CONDA_DRIVER_ACTIVE_$_dvz_conda_level"
if [ "$(printenv "$_dvz_conda_active" || true)" = 1 ]; then
    if [ "${VK_DRIVER_FILES-}" = "$CONDA_PREFIX/share/vulkan/icd.d/MoltenVK_icd.json" ]; then
        if [ "$(printenv "$_dvz_conda_present" || true)" = x ]; then
            export VK_DRIVER_FILES="$(printenv "$_dvz_conda_backup" || true)"
        else
            unset VK_DRIVER_FILES
        fi
    fi
    _dvz_conda_previous_owner=$(printenv "$_dvz_conda_owner" || true)
    if [ -n "$_dvz_conda_previous_owner" ]; then
        export _DVZ_CONDA_DRIVER_OWNED="$_dvz_conda_previous_owner"
    else
        unset _DVZ_CONDA_DRIVER_OWNED
    fi
    unset "$_dvz_conda_backup" "$_dvz_conda_present" "$_dvz_conda_owner" "$_dvz_conda_active"
fi
unset _dvz_conda_level _dvz_conda_backup _dvz_conda_present _dvz_conda_owner _dvz_conda_active _dvz_conda_previous_owner
