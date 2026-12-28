<?php
/**
 * @file
 * A person's own password and e-mail address through the panel interface.
 *
 * Both go through the panel's own account form, submitted as the person, which
 * asks for the current password. Nobody else's account is changed here.
 */

/**
 * The longest password the panel's login form takes.
 */
define('HOSTING_API_PASSWORD_LENGTH', 128);

/**
 * POST account/password: a new password. It ends every other sign-in.
 *
 * As on the page, where the browser that changes it gets a new session and all
 * others end: this sign-in goes on under a new token, which is in this answer
 * alone, and the token of the call opens nothing any more. Whoever loses the
 * answer signs in with the new password.
 */
function hosting_api_account_password($request) {
  $body = hosting_api_account_sent($request['body'], array('current', 'password'));
  // The form lets a longer one through, and its login form then refuses it.
  if (drupal_strlen($body['password']) > HOSTING_API_PASSWORD_LENGTH) {
    $say = 'It has to be shorter: ' . HOSTING_API_PASSWORD_LENGTH . ' characters at most.';
    hosting_api_refuse('invalid', '', array('password' => $say));
  }
  $before = $GLOBALS['user']->pass;
  $account = hosting_api_account_submit(array(
    'current_pass' => $body['current'],
    'pass' => array('pass1' => $body['password'], 'pass2' => $body['password']),
  ), array('current_pass' => 'current', 'pass' => 'password'));
  if ($account->pass === $before) {
    throw new Exception('The account form changed no password and gave no reason.');
  }

  // Drupal ends no session of a request that may not touch its own.
  module_load_include('inc', 'hosting_api', 'hosting_api.people');
  hosting_api_person_end_sessions($account->uid);

  // Every sign-in here holds a mark of the old password and ends by that.
  $token = bin2hex(drupal_random_bytes(32));
  db_update('hosting_api_token')
    ->fields(array(
      'token_hash' => hash_hmac('sha256', $token, hosting_api_box_key()),
      'fingerprint' => hosting_api_fingerprint($account),
    ))
    ->condition('tid', $request['sign_in']->tid)
    ->execute();
  return array(
    'object' => 0,
    'task' => 0,
    'data' => array('changed' => 'password'),
    'once' => array('token' => $token),
  );
}

/**
 * POST account/email: a new e-mail address. Every sign-in goes on.
 */
function hosting_api_account_email($request) {
  $body = hosting_api_account_sent($request['body'], array('current', 'mail'));
  $account = hosting_api_account_submit(array(
    'current_pass' => $body['current'],
    'mail' => $body['mail'],
  ), array('current_pass' => 'current', 'mail' => 'mail'));
  if ($account->mail !== $body['mail']) {
    throw new Exception('The account form changed no address and gave no reason.');
  }
  return array(
    'object' => 0,
    'task' => 0,
    'data' => array('changed' => 'mail', 'mail' => $account->mail),
  );
}

/**
 * The fields of a change, each of them needed, without the spaces around them.
 *
 * Drupal stores a password and an address without them as well.
 */
function hosting_api_account_sent($body, $names) {
  $sent = array();
  $wrong = array();
  foreach ($names as $name) {
    if (!isset($body[$name]) || !is_string($body[$name]) || trim($body[$name]) === '') {
      $wrong[$name] = 'This field is needed.';
    }
    else {
      $sent[$name] = trim($body[$name]);
    }
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
  return $sent;
}

/**
 * Submits the account form as this person, or refuses with what it says.
 *
 * @param array $names
 *   The field of the interface for each control the form can complain about.
 *
 * @return object
 *   The account as it is stored now, as whom the call goes on.
 */
function hosting_api_account_submit($values, $names) {
  $uid = $GLOBALS['user']->uid;
  // Whoever may not open the page changes nothing here either.
  $page = menu_get_item('user/' . $uid . '/edit');
  if (!$page || !$page['access']) {
    hosting_api_refuse('not_allowed');
  }
  // The form asks for it only when something differs, and tells who has it
  // wrong what else is.
  require_once DRUPAL_ROOT . '/' . variable_get('password_inc', 'includes/password.inc');
  if (!user_check_password($values['current_pass'], $GLOBALS['user'])) {
    $what = isset($values['mail']) ? t('E-mail address') : t('Password');
    $say = hosting_api_account_words(t("Your current password is missing or incorrect; it's required to change the %name.", array('%name' => $what)));
    hosting_api_refuse('invalid', '', array('current' => $say));
  }
  module_load_include('inc', 'user', 'user.pages');
  $state = array(
    'values' => $values + array('op' => t('Save')),
    'programmed_bypass_access_check' => FALSE,
    // This is no visit from a one-time link, which would need no password.
    'user_pass_reset' => FALSE,
  );
  // A copy: the form writes what was sent into the account it is given.
  drupal_form_submit('user_profile_form', $state, clone $GLOBALS['user']);
  $errors = array_filter(form_get_errors() ? form_get_errors() : array(), 'strlen');
  if ($errors) {
    $said = array();
    foreach ($errors as $control => $text) {
      $said[isset($names[$control]) ? $names[$control] : $control] = hosting_api_account_words($text);
    }
    hosting_api_refuse('invalid', '', $said);
  }
  $form = isset($state['complete form']['account']) ? $state['complete form']['account'] : array();
  foreach (array_diff_key($names, array('current_pass' => 1)) as $control => $name) {
    if (!isset($form[$control]) || !empty($form[$control]['#disabled']) || (isset($form[$control]['#access']) && !$form[$control]['#access'])) {
      hosting_api_refuse('field_not_allowed', '', array($name => 'You may not change this.'));
    }
  }
  $account = hosting_api_act_as($uid);
  if (!$account) {
    throw new Exception('The account is gone after its change.');
  }
  return $account;
}

/**
 * What the form says, as plain text.
 */
function hosting_api_account_words($text) {
  module_load_include('inc', 'hosting_api', 'hosting_api.read');
  return hosting_api_plain($text);
}
