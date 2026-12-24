<?php
/**
 * @file
 * Expose the panel interface feature to hostmaster.
 */

/**
 * Implements hook_hosting_feature().
 */
function hosting_api_hosting_feature() {
  // A disabled feature's key becomes a word of Drush's exclude list, so it must
  // never be the name of a directory or a command file of the backend.
  $features['panelapi'] = array(
    'title' => t('Panel interface for programs on this server'),
    'description' => t('Lets one other program on the same server show the panel to a person who signs in with their panel account, make or change a site for them, and start its tasks. It answers only where the server\'s administrator has switched it on, and only to accounts with the permission to use it.'),
    // Ships disabled, and its permission is granted to no role.
    'status' => HOSTING_FEATURE_DISABLED,
    'module' => 'hosting_api',
    'group' => 'experimental',
    'grant_permissions' => FALSE,
  );
  return $features;
}
