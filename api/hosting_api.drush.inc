<?php
/**
 * @file
 * Drush commands for the operator of a server with the panel interface.
 *
 * Neither changes a site or a task. PHP 5.6 floor: Drush loads this file with
 * the panel, whether or not the module is on.
 */

/**
 * Implements hook_drush_command().
 */
function hosting_api_drush_command() {
  $items['hosting-api-state'] = array(
    'description' => dt('Show whether the panel interface is on, who may use it and how many are signed in.'),
    'bootstrap' => DRUSH_BOOTSTRAP_DRUPAL_FULL,
  );
  $items['hosting-api-end-all'] = array(
    'description' => dt('End every sign-in made through the panel interface.'),
    'bootstrap' => DRUSH_BOOTSTRAP_DRUPAL_FULL,
  );
  return $items;
}

/**
 * Drush callback: the state, one fact a line.
 */
function drush_hosting_api_state() {
  if (!module_exists('hosting_api')) {
    drush_print('module: off');
    return;
  }
  $roles = array_values(user_roles(TRUE, 'use the panel interface'));
  $live = db_query('SELECT COUNT(*) AS sign_ins, COUNT(DISTINCT uid) AS people FROM {hosting_api_token} WHERE created > :born AND used > :used', array(
    ':born' => REQUEST_TIME - HOSTING_API_TOTAL,
    ':used' => REQUEST_TIME - HOSTING_API_IDLE,
  ))->fetchObject();
  $why = hosting_panel_write_refusal();
  drush_print('module: on');
  drush_print('version: ' . HOSTING_API_VERSION);
  drush_print('roles that may use it: ' . ($roles ? implode(', ', $roles) : 'none'));
  drush_print('sign-ins: ' . (int) $live->sign_ins);
  drush_print('people signed in: ' . (int) $live->people);
  drush_print('requests kept: ' . (int) db_query('SELECT COUNT(*) FROM {hosting_api_request}')->fetchField());
  drush_print('panel takes changes: ' . ($why === '' ? 'yes' : 'no, ' . $why));
  // Only the panel's web pool has it.
  drush_print('key of this server: not to be seen from the command line');
}

/**
 * Drush callback: ends every sign-in.
 */
function drush_hosting_api_end_all() {
  if (!module_exists('hosting_api')) {
    drush_print('module: off');
    return;
  }
  drush_print('sign-ins ended: ' . (int) db_delete('hosting_api_token')->execute());
}
