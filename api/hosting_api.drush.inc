<?php
/**
 * @file
 * Drush commands for the operator of a server with the panel interface.
 *
 * None changes a site or a task. PHP 5.6 floor: Drush loads this file with
 * the panel, whether or not the module is on.
 */

/**
 * Implements hook_drush_command().
 */
function hosting_api_drush_command() {
  $items['hosting-api-state'] = array(
    'description' => dt('Show whether the panel interface is on, who may use it and how many are signed in, or why a call failed.'),
    'arguments' => array(
      'reference' => dt('The reference a caller was given with "failed": shows the reason instead.'),
    ),
    'bootstrap' => DRUSH_BOOTSTRAP_DRUPAL_FULL,
  );
  $items['hosting-api-end-all'] = array(
    'description' => dt('End every sign-in made through the panel interface.'),
    'bootstrap' => DRUSH_BOOTSTRAP_DRUPAL_FULL,
  );
  return $items;
}

/**
 * Drush callback: the state, or a failed call, one fact a line.
 */
function drush_hosting_api_state($reference = '') {
  if (!module_exists('hosting_api')) {
    drush_print('module: off');
    return;
  }
  if ($reference !== '') {
    // The table is missing until the panel's database update has run.
    $row = db_table_exists('hosting_api_failure') ? db_query('SELECT * FROM {hosting_api_failure} WHERE reference = :reference', array(':reference' => $reference))->fetchObject() : FALSE;
    if (!$row) {
      return drush_set_error('HOSTING_API_REFERENCE', dt('No call that failed has this reference. They are kept for 90 days.'));
    }
    drush_print('when: ' . format_date($row->created, 'custom', 'Y-m-d H:i:s'));
    drush_print('account: ' . $row->uid);
    drush_print('call: ' . $row->address);
    drush_print('reason: ' . $row->reason);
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
