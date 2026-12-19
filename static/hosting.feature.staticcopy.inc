<?php
/**
 * @file
 * Expose the static copies feature to hostmaster.
 */

/**
 * Implements hook_hosting_feature().
 */
function hosting_static_hosting_feature() {
  // The feature key must NOT be 'static': a disabled feature's key is written
  // verbatim into the Aegir-wide drushrc $options['exclude'] (see
  // Provision_Config_Drushrc_Aegir), which Drush 8 merges into its
  // commandfile-discovery basename blacklist. The key 'static' would skip the
  // .drush/sys/provision/static/ engine layer on every backend Drush call
  // while the feature is off.
  $features['staticcopy'] = array(
    'title' => t('Static copies of retiring sites'),
    'description' => t('Make a static copy of a Drupal or Backdrop site that is no longer edited, and put it in the site\'s place: files only, with no database and no PHP. Needs Grav support, whose no-database server the copies attach to. Both tasks stay hidden until their permissions are granted to a role.'),
    // Ships disabled, and its permissions are granted to no role.
    'status' => HOSTING_FEATURE_DISABLED,
    'module' => 'hosting_static',
    'group' => 'experimental',
    'grant_permissions' => FALSE,
  );
  return $features;
}
